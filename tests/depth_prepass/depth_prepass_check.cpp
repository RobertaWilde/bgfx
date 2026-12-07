#include <bgfx/depth_prepass.h>
#include <bgfx/defines.h>

#include <chrono>
#include <cstdio>
#include <string>

using namespace bgfx::depth_prepass;

namespace
{
	int g_checks = 0;
	int g_failures = 0;

	void check(bool _condition, const char* _file, int _line, const char* _expression)
	{
		++g_checks;
		if (!_condition)
		{
			++g_failures;
			std::printf("FAIL %s:%d: %s\n", _file, _line, _expression);
		}
	}

	#define CHECK(_condition) check((_condition), __FILE__, __LINE__, #_condition)

	template<typename ActualT, typename ExpectedT>
	void checkEqual(ActualT _actual, ExpectedT _expected, const char* _file, int _line, const char* _expression)
	{
		++g_checks;
		if (!(_actual == _expected))
		{
			++g_failures;
			std::printf("FAIL %s:%d: %s -> %lld != %lld\n"
				, _file
				, _line
				, _expression
				, static_cast<long long>(_actual)
				, static_cast<long long>(_expected)
				);
		}
	}

	#define CHECK_EQ(_actual, _expected) \
		checkEqual((_actual), (_expected), __FILE__, __LINE__, #_actual " == " #_expected)

	FrameInput makeFrame(uint32_t _frame, uint64_t _opaque, uint64_t _transparent = 0)
	{
		FrameInput input;
		input.frameNum = _frame;
		input.viewportPixels = 1000000;
		input.totalFragments = _opaque + _transparent;
		input.opaqueFragments = _opaque;
		input.transparentFragments = _transparent;
		input.opaqueCoveredPixels = 1000000;
		if (input.opaqueCoveredPixels > _opaque)
		{
			input.opaqueCoveredPixels = _opaque;
		}
		input.prepassTriangles = 1000;
		input.opaqueDraws = 100;
		input.bandwidthGBps = 100.0f;
		input.depthBytesPerPixel = 4.0f;
		input.mainPassBytesPerFragment = 4.0f;
		input.prepass = passStateFromBgfxState(BGFX_STATE_DEFAULT, true);
		input.main = passStateFromBgfxState(
			BGFX_STATE_WRITE_RGB
			| BGFX_STATE_WRITE_A
			| BGFX_STATE_WRITE_Z
			| BGFX_STATE_DEPTH_TEST_LEQUAL
			, false
			);
		input.prepass.depthTarget = 1;
		input.main.depthTarget = 1;
		input.prepass.depthFormat = 2;
		input.main.depthFormat = 2;
		input.prepass.sampleCount = 1;
		input.main.sampleCount = 1;
		return input;
	}

	void testRecordHasCostBenefitAndHistory()
	{
		Config config;
		config.enableRatio = 1.10f;
		config.disableRatio = 0.90f;
		config.switchFrames = 3;

		Controller controller(config);
		const FrameInput frame = makeFrame(41, 4000000);
		const Record& first = controller.decide(frame);

		CHECK_EQ(first.frameNum, 41u);
		CHECK_EQ(first.totalFragments, 4000000ull);
		CHECK_EQ(first.opaqueFragments, 4000000ull);
		CHECK_EQ(first.visibleOpaquePixels, 1000000ull);
		CHECK_EQ(first.hiddenOpaqueFragments, 3000000ull);
		CHECK_EQ(first.overdrawRate, 4.0f);
		CHECK_EQ(first.opaqueOverdrawRate, 4.0f);
		CHECK_EQ(first.prepassBandwidthBytes, 8000000ull);
		CHECK_EQ(first.mainPassSavedBytes, 12000000ull);
		CHECK_EQ(first.prepassCostNs, 80000ull);
		CHECK_EQ(first.benefitNs, 120000ull);
		CHECK_EQ(first.netBenefitNs, 40000ll);
		CHECK(first.benefitCostRatio > 1.49f);
		CHECK(first.benefitCostRatio < 1.51f);
		CHECK(first.togglePending);
		CHECK(!first.prepassEnabled);

		controller.decide(makeFrame(42, 4000000));
		const Record& enabled = controller.decide(makeFrame(43, 4000000));
		CHECK(enabled.prepassEnabled);
		CHECK_EQ(enabled.reason, Reason::AutoEnabled);
		CHECK_EQ(controller.historyCount(), 3u);

		char output[512];
		const size_t len = formatRecord(enabled, output, sizeof(output));
		CHECK(len > 0);
		CHECK(std::string(output).find("frame=43") != std::string::npos);
		CHECK(std::string(output).find("overdraw=4.000") != std::string::npos);
		CHECK(std::string(output).find("prepassCost=80000ns") != std::string::npos);
		CHECK(std::string(output).find("benefit=120000ns") != std::string::npos);
		CHECK(std::string(output).find("reason=AutoEnabled") != std::string::npos);
	}

	void testZeroOverdraw()
	{
		Controller controller;
		const Record& record = controller.decide(makeFrame(50, 1000000));

		CHECK_EQ(record.overdrawRate, 1.0f);
		CHECK_EQ(record.hiddenOpaqueFragments, 0ull);
		CHECK_EQ(record.benefitNs, 0ull);
		CHECK_EQ(record.prepassCostNs, 80000ull);
		CHECK_EQ(record.reason, Reason::NoOverdraw);
		CHECK(!record.prepassEnabled);
	}

	void testAllTransparentScene()
	{
		Controller controller;
		const Record& record = controller.decide(makeFrame(60, 0, 4000000));

		CHECK_EQ(record.overdrawRate, 4.0f);
		CHECK_EQ(record.opaqueOverdrawRate, 0.0f);
		CHECK_EQ(record.visibleOpaquePixels, 0ull);
		CHECK_EQ(record.hiddenOpaqueFragments, 0ull);
		CHECK_EQ(record.benefitNs, 0ull);
		CHECK_EQ(record.reason, Reason::AllTransparent);
		CHECK(!record.prepassEnabled);
	}

	void testEmptySceneHasZeroOverdraw()
	{
		Controller controller;
		const Record& record = controller.decide(makeFrame(65, 0, 0));

		CHECK_EQ(record.overdrawRate, 0.0f);
		CHECK_EQ(record.opaqueOverdrawRate, 0.0f);
		CHECK_EQ(record.reason, Reason::NoOverdraw);
		CHECK(!record.prepassEnabled);
	}

	void testPrepassMainPassMismatch()
	{
		Controller controller;
		FrameInput input = makeFrame(70, 4000000);

		input.main.depthFunc = DepthFunc::Less;
		const Record& funcMismatch = controller.decide(input);
		CHECK_EQ(funcMismatch.compatibility, Compatibility::MainDepthFuncMismatch);
		CHECK_EQ(funcMismatch.reason, Reason::PassMismatch);
		CHECK(!funcMismatch.prepassEnabled);

		input = makeFrame(71, 4000000);
		input.main.depthFormat = 3;
		const Record& formatMismatch = controller.decide(input);
		CHECK_EQ(formatMismatch.compatibility, Compatibility::DepthFormatMismatch);
		CHECK(!formatMismatch.prepassEnabled);

		input = makeFrame(72, 4000000);
		input.main.depthTarget = 2;
		const Record& targetMismatch = controller.decide(input);
		CHECK_EQ(targetMismatch.compatibility, Compatibility::DepthTargetMismatch);
		CHECK(!targetMismatch.prepassEnabled);

		input = makeFrame(73, 4000000);
		input.prepass.colorWrite = true;
		const Record& colorMismatch = controller.decide(input);
		CHECK_EQ(colorMismatch.compatibility, Compatibility::PrepassColorWriteEnabled);
		CHECK(!colorMismatch.prepassEnabled);
	}

	void testSwitchJitterAndDebounce()
	{
		Config config;
		config.enableRatio = 1.10f;
		config.disableRatio = 0.90f;
		config.switchFrames = 3;

		Controller controller(config);

		for (uint32_t ii = 0; ii < 20; ++ii)
		{
			controller.decide(makeFrame(100 + ii, 0 == (ii & 1u) ? 4000000 : 1500000));
			CHECK(!controller.lastRecord().prepassEnabled);
			CHECK(controller.lastRecord().pendingFrames < config.switchFrames);
		}

		for (uint32_t ii = 0; ii < 3; ++ii)
		{
			controller.decide(makeFrame(200 + ii, 4000000));
		}
		CHECK(controller.lastRecord().prepassEnabled);

		for (uint32_t ii = 0; ii < 20; ++ii)
		{
			controller.decide(makeFrame(300 + ii, 0 == (ii & 1u) ? 1500000 : 4000000));
			CHECK(controller.lastRecord().prepassEnabled);
			CHECK(controller.lastRecord().pendingFrames < config.switchFrames);
		}
	}

	void testExplicitModesAndInvalidInput()
	{
		Controller controller;

		controller.setMode(Mode::Enabled);
		const Record& forced = controller.decide(makeFrame(400, 4000000));
		CHECK(forced.prepassEnabled);
		CHECK_EQ(forced.reason, Reason::ForcedEnabled);

		FrameInput mismatch = makeFrame(401, 4000000);
		mismatch.main.depthTest = false;
		const Record& disabledBySafety = controller.decide(mismatch);
		CHECK(!disabledBySafety.prepassEnabled);
		CHECK_EQ(disabledBySafety.reason, Reason::PassMismatch);

		controller.setMode(Mode::Disabled);
		const Record& modeDisabled = controller.decide(makeFrame(402, 4000000));
		CHECK(!modeDisabled.prepassEnabled);
		CHECK_EQ(modeDisabled.reason, Reason::ModeDisabled);

		FrameInput invalid = makeFrame(403, 4000000);
		invalid.bandwidthGBps = -1.0f;
		const Record& invalidRecord = controller.decide(invalid);
		CHECK(!invalidRecord.prepassEnabled);
		CHECK_EQ(invalidRecord.reason, Reason::InvalidInput);

		FrameInput zeroViewport = makeFrame(404, 4000000);
		zeroViewport.viewportPixels = 0;
		const Record& zeroRecord = controller.decide(zeroViewport);
		CHECK(!zeroRecord.prepassEnabled);
		CHECK_EQ(zeroRecord.reason, Reason::ZeroViewport);
	}

	void testHistoryRing()
	{
		Controller controller;
		for (uint32_t ii = 0; ii < Controller::kHistoryCapacity + 10; ++ii)
		{
			controller.decide(makeFrame(ii, 4000000));
		}

		CHECK_EQ(controller.historyCount(), Controller::kHistoryCapacity);
		CHECK_EQ(controller.historyAt(0).frameNum, 10u);
		CHECK_EQ(controller.historyAt(Controller::kHistoryCapacity - 1).frameNum
			, Controller::kHistoryCapacity + 9u);
		CHECK_EQ(controller.lastRecord().frameNum, Controller::kHistoryCapacity + 9u);
	}

	bool runPerformanceGate(bool _enforce)
	{
		std::printf("[perf] per-frame decision gate 0.1 ms\n");

		Controller controller;
		FrameInput input = makeFrame(0, 4000000);
		volatile uint32_t sink = 0;

		for (uint32_t ii = 0; ii < 100; ++ii)
		{
			input.frameNum = ii;
			controller.decide(input);
		}

		constexpr uint32_t kBatchSize = 1000;
		constexpr uint32_t kBatchCount = 10;
		constexpr uint32_t kIterations = kBatchSize * kBatchCount;
		double maxFrameMs = 0.0;
		double worstBatchMs = 0.0;
		const auto start = std::chrono::steady_clock::now();
		for (uint32_t batch = 0; batch < kBatchCount; ++batch)
		{
			const auto batchStart = std::chrono::steady_clock::now();
			for (uint32_t ii = 0; ii < kBatchSize; ++ii)
			{
				const uint32_t index = batch * kBatchSize + ii;
				input.frameNum = index;
				input.opaqueFragments = 0 == (index & 1u) ? 4000000 : 1500000;
				input.totalFragments = input.opaqueFragments;
				const auto frameStart = std::chrono::steady_clock::now();
				const Record& record = controller.decide(input);
				const auto frameEnd = std::chrono::steady_clock::now();
				const double frameMs = std::chrono::duration<double, std::milli>(frameEnd - frameStart).count();
				maxFrameMs = frameMs > maxFrameMs ? frameMs : maxFrameMs;
				sink += record.prepassCostNs == 0 ? 1u : 0u;
			}
			const auto batchEnd = std::chrono::steady_clock::now();
			const double batchMs = std::chrono::duration<double, std::milli>(batchEnd - batchStart).count();
			const double batchPerFrameMs = batchMs / double(kBatchSize);
			worstBatchMs = batchPerFrameMs > worstBatchMs ? batchPerFrameMs : worstBatchMs;
		}
		const auto end = std::chrono::steady_clock::now();

		const double elapsedMs = std::chrono::duration<double, std::milli>(end - start).count();
		const double perFrameMs = elapsedMs / double(kIterations);
		std::printf("       elapsed=%.4f ms per-frame=%.6f ms worst-batch=%.6f ms max-frame=%.6f ms checksum=%u\n"
			, elapsedMs
			, perFrameMs
			, worstBatchMs
			, maxFrameMs
			, unsigned(sink)
			);

		if (perFrameMs > 0.1 || worstBatchMs > 0.1)
		{
			std::printf("       PERF GATE FAILED\n");
			if (_enforce)
			{
				++g_failures;
			}
			return false;
		}

		return true;
	}
}

int main(int _argc, char** _argv)
{
	const bool requirePerf = 1 < _argc && std::string(_argv[1]) == "--require-perf";

	testRecordHasCostBenefitAndHistory();
	testZeroOverdraw();
	testAllTransparentScene();
	testEmptySceneHasZeroOverdraw();
	testPrepassMainPassMismatch();
	testSwitchJitterAndDebounce();
	testExplicitModesAndInvalidInput();
	testHistoryRing();
	runPerformanceGate(requirePerf);

	std::printf("%d checks, %d failures\n", g_checks, g_failures);
	return 0 == g_failures ? 0 : 1;
}
