#include <bgfx/depth_conventions.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>

namespace dc = bgfx::depth_conventions;

namespace
{

int g_failures = 0;

void check(bool _condition, const char* _expression, int _line)
{
	if (!_condition)
	{
		std::printf("FAIL %s:%d: %s\n", __FILE__, _line, _expression);
		++g_failures;
	}
}

void checkNear(float _actual, float _expected, float _epsilon, const char* _expression, int _line)
{
	const bool ok = std::isfinite(_actual) && std::fabs(_actual - _expected) <= _epsilon;
	if (!ok)
	{
		std::printf("FAIL %s:%d: %s (actual=%.9g expected=%.9g)\n"
			, __FILE__, _line, _expression, double(_actual), double(_expected)
			);
		++g_failures;
	}
}

#define CHECK(condition) check((condition), #condition, __LINE__)
#define CHECK_NEAR(actual, expected, epsilon) checkNear((actual), (expected), (epsilon), #actual, __LINE__)

bool matricesClose(const float* _left, const float* _right, float _epsilon = 1.0e-5f)
{
	for (uint32_t ii = 0; ii < 16; ++ii)
	{
		if (!std::isfinite(_left[ii])
		||  !std::isfinite(_right[ii])
		||  std::fabs(_left[ii] - _right[ii]) > _epsilon)
		{
			return false;
		}
	}
	return true;
}

float ndcZ(const float _matrix[16], float _eyeZ)
{
	const float clipZ = _matrix[10] * _eyeZ + _matrix[14];
	const float clipW = _matrix[11] * _eyeZ + _matrix[15];
	return clipZ / clipW;
}

float ndcY(const float _matrix[16], float _eyeY, float _eyeZ)
{
	const float clipY = _matrix[5] * _eyeY + _matrix[13];
	const float clipW = _matrix[11] * _eyeZ + _matrix[15];
	return clipY / clipW;
}

void testBackendTable()
{
	std::printf("[test] backend-NDC z-Y-projection table\n");
	CHECK(dc::tableIsConsistent());
	CHECK(static_cast<uint32_t>(dc::kBackendConventionTable[bgfx::RendererType::Count - 1].backend)
		== static_cast<uint32_t>(bgfx::RendererType::WebGPU));

	const dc::ConventionTableEntry& opengl = dc::conventionEntry(bgfx::RendererType::OpenGL);
	CHECK(opengl.zRange == dc::ZRange::MinusOneToOne);
	CHECK(opengl.zMin == -1.0f && opengl.zMax == 1.0f);
	CHECK(opengl.yDirection == dc::YDirection::BottomToTop);
	CHECK(opengl.yAxisSign == 1.0f);
	CHECK(opengl.expectedHomogeneousDepth);
	CHECK(opengl.expectedOriginBottomLeft);
	CHECK(opengl.projectionModel == dc::ProjectionModel::BxColumnMajor);
	CHECK(std::string(opengl.projectionConvention).find("Z [-1,1]") != std::string::npos);

	const dc::ConventionTableEntry& gles = dc::conventionEntry(bgfx::RendererType::OpenGLES);
	CHECK(gles.zRange == dc::ZRange::MinusOneToOne);
	CHECK(gles.yDirection == dc::YDirection::BottomToTop);
	CHECK(gles.expectedHomogeneousDepth && gles.expectedOriginBottomLeft);

	const bgfx::RendererType::Enum zeroToOneBackends[] =
	{
		bgfx::RendererType::Direct3D11,
		bgfx::RendererType::Direct3D12,
		bgfx::RendererType::Vulkan,
		bgfx::RendererType::Metal,
		bgfx::RendererType::WebGPU,
	};

	for (bgfx::RendererType::Enum backend : zeroToOneBackends)
	{
		const dc::ConventionTableEntry& entry = dc::conventionEntry(backend);
		CHECK(entry.zRange == dc::ZRange::ZeroToOne);
		CHECK(entry.zMin == 0.0f && entry.zMax == 1.0f);
		CHECK(entry.yDirection == dc::YDirection::TopToBottom);
		CHECK(entry.yAxisSign == -1.0f);
		CHECK(!entry.expectedHomogeneousDepth);
		CHECK(!entry.expectedOriginBottomLeft);
	}

	std::printf("       rows=%zu OpenGL=[-1,1]/bottom-top D3D/VK/Metal/WebGPU=[0,1]/top-bottom\n"
		, sizeof(dc::kBackendConventionTable) / sizeof(dc::kBackendConventionTable[0])
		);
}

void testInitializationValidation()
{
	std::printf("[test] initialization and caps validation\n");
	for (uint32_t ii = 0; ii < bgfx::RendererType::Count; ++ii)
	{
		const dc::ConventionTableEntry& entry = dc::kBackendConventionTable[ii];
		dc::RuntimeConvention observed{};
		observed.backend = entry.backend;
		observed.zRange = entry.zRange;
		observed.yDirection = entry.yDirection;
		observed.capsHomogeneousDepth = entry.expectedHomogeneousDepth;
		observed.capsOriginBottomLeft = entry.expectedOriginBottomLeft;

		const dc::ValidationReport report = dc::validateRuntimeConvention(observed);
		CHECK(report.ok);
		if (!report.ok)
		{
			std::printf("       row %u report: %s\n", ii, report.message);
		}
	}

	bgfx::Caps caps{};
	caps.rendererType = bgfx::RendererType::Direct3D11;
	caps.homogeneousDepth = true;
	caps.originBottomLeft = false;
	dc::ValidationReport depthMismatch = dc::validateCapsConvention(caps);
	CHECK(!depthMismatch.ok);
	CHECK(dc::hasStatus(depthMismatch.status, dc::Status::ZRangeMismatch));
	CHECK(std::string(depthMismatch.message).find("homogeneousDepth") != std::string::npos);

	caps.rendererType = bgfx::RendererType::OpenGL;
	caps.homogeneousDepth = true;
	caps.originBottomLeft = false;
	dc::ValidationReport yMismatch = dc::validateCapsConvention(caps);
	CHECK(!yMismatch.ok);
	CHECK(dc::hasStatus(yMismatch.status, dc::Status::YDirectionMismatch));

	dc::RuntimeConvention unknown{};
	unknown.backend = static_cast<bgfx::RendererType::Enum>(bgfx::RendererType::Count);
	dc::ValidationReport unknownReport = dc::validateRuntimeConvention(unknown);
	CHECK(!unknownReport.ok);
	CHECK(dc::hasStatus(unknownReport.status, dc::Status::UnknownBackend));
}

void testPerspectiveDepthAndYFlip()
{
	std::printf("[test] perspective Z ranges and Y flip\n");
	const float fovy = 60.0f * 3.14159265358979323846f / 180.0f;

	float glProjection[16] = {};
	float d3dProjection[16] = {};
	float roundTrip[16] = {};
	float expectedD3D[16] = {};

	dc::makeTestPerspective(glProjection, fovy, 16.0f / 9.0f, 0.1f, 100.0f
		, dc::ZRange::MinusOneToOne, dc::YDirection::BottomToTop);
	dc::convertProjectionMatrix(glProjection, d3dProjection
		, dc::conventionEntry(bgfx::RendererType::OpenGL)
		, dc::conventionEntry(bgfx::RendererType::Direct3D11));
	dc::makeTestPerspective(expectedD3D, fovy, 16.0f / 9.0f, 0.1f, 100.0f
		, dc::ZRange::ZeroToOne, dc::YDirection::TopToBottom);

	CHECK(matricesClose(d3dProjection, expectedD3D, 1.0e-6f));
	CHECK(dc::inspectProjection(glProjection) == dc::ProjectionKind::Perspective);
	CHECK(dc::validateProjectionMatrix(glProjection, dc::conventionEntry(bgfx::RendererType::OpenGL)).ok);

	CHECK_NEAR(ndcZ(glProjection, 0.1f), -1.0f, 1.0e-5f);
	CHECK_NEAR(ndcZ(glProjection, 100.0f), 1.0f, 1.0e-5f);
	CHECK_NEAR(ndcZ(d3dProjection, 0.1f), 0.0f, 1.0e-5f);
	CHECK_NEAR(ndcZ(d3dProjection, 100.0f), 1.0f, 1.0e-5f);

	CHECK(glProjection[5] > 0.0f);
	CHECK(d3dProjection[5] < 0.0f);
	CHECK_NEAR(d3dProjection[5], -glProjection[5], 1.0e-6f);
	CHECK(ndcY(glProjection, 0.01f, 0.1f) > 0.0f);
	CHECK(ndcY(d3dProjection, 0.01f, 0.1f) < 0.0f);

	dc::convertProjectionMatrix(d3dProjection, roundTrip
		, dc::conventionEntry(bgfx::RendererType::Direct3D11)
		, dc::conventionEntry(bgfx::RendererType::OpenGL));
	CHECK(matricesClose(roundTrip, glProjection, 1.0e-5f));
	CHECK_NEAR(ndcZ(roundTrip, 0.1f), -1.0f, 1.0e-5f);
	CHECK(ndcY(roundTrip, 0.01f, 0.1f) > 0.0f);

	float reversedRange[16] = {};
	dc::convertProjectionMatrix(expectedD3D, reversedRange
		, dc::MatrixRemap{2.0f, -1.0f, -1.0f});
	CHECK(matricesClose(reversedRange, glProjection, 1.0e-5f));
}

void testOrthographicBoundary()
{
	std::printf("[test] orthographic projection boundary\n");
	float glOrtho[16] = {};
	float d3dOrtho[16] = {};
	float expectedD3D[16] = {};

	dc::makeTestOrthographic(glOrtho, -800.0f, 800.0f, -450.0f, 450.0f, 0.0f, 1000.0f
		, dc::ZRange::MinusOneToOne, dc::YDirection::BottomToTop);
	dc::convertProjectionMatrix(glOrtho, d3dOrtho
		, dc::conventionEntry(bgfx::RendererType::OpenGL)
		, dc::conventionEntry(bgfx::RendererType::Vulkan));
	dc::makeTestOrthographic(expectedD3D, -800.0f, 800.0f, -450.0f, 450.0f, 0.0f, 1000.0f
		, dc::ZRange::ZeroToOne, dc::YDirection::TopToBottom);

	CHECK(dc::inspectProjection(glOrtho) == dc::ProjectionKind::Orthographic);
	CHECK(dc::inspectProjection(d3dOrtho) == dc::ProjectionKind::Orthographic);
	CHECK(matricesClose(d3dOrtho, expectedD3D, 1.0e-6f));
	CHECK(dc::validateProjectionMatrix(glOrtho, dc::conventionEntry(bgfx::RendererType::OpenGL), dc::ProjectionKind::Orthographic).ok);
	CHECK(dc::validateProjectionMatrix(d3dOrtho, dc::conventionEntry(bgfx::RendererType::Vulkan), dc::ProjectionKind::Orthographic).ok);

	CHECK_NEAR(ndcZ(glOrtho, 0.0f), -1.0f, 1.0e-6f);
	CHECK_NEAR(ndcZ(glOrtho, 1000.0f), 1.0f, 1.0e-6f);
	CHECK_NEAR(ndcZ(d3dOrtho, 0.0f), 0.0f, 1.0e-6f);
	CHECK_NEAR(ndcZ(d3dOrtho, 1000.0f), 1.0f, 1.0e-6f);

	CHECK(glOrtho[5] > 0.0f);
	CHECK(d3dOrtho[5] < 0.0f);
}

void testMidSubmissionBackendSwitch()
{
	std::printf("[test] backend switch during submission commit\n");
	dc::ConventionSubmissionGuard guard;
	const dc::ValidationReport initReport = guard.initialize(
		bgfx::RendererType::OpenGL, true, true);
	CHECK(initReport.ok);
	CHECK(guard.activeBackend() == bgfx::RendererType::OpenGL);
	CHECK(guard.generation() == 1);

	float glProjection[16] = {};
	float d3dProjection[16] = {};
	dc::makeTestPerspective(glProjection, 1.0472f, 1.7778f, 0.1f, 100.0f
		, dc::ZRange::MinusOneToOne, dc::YDirection::BottomToTop);
	dc::makeTestPerspective(d3dProjection, 1.0472f, 1.7778f, 0.1f, 100.0f
		, dc::ZRange::ZeroToOne, dc::YDirection::TopToBottom);

	CHECK(guard.beginSubmission());
	CHECK(guard.checkProjection(glProjection, dc::ProjectionKind::Perspective) == dc::Status::Ok);

	const dc::ValidationReport switchReport = guard.switchBackend(
		bgfx::RendererType::Direct3D11, false, false);
	CHECK(switchReport.ok);
	CHECK(guard.activeBackend() == bgfx::RendererType::Direct3D11);
	CHECK(guard.switchCount() == 1);
	CHECK(guard.generation() == 2);

	CHECK(guard.checkProjection(d3dProjection, dc::ProjectionKind::Perspective)
		== dc::Status::BackendChangedDuringCommit);
	CHECK(guard.commitSubmission() == dc::Status::BackendChangedDuringCommit);
	CHECK(!guard.submissionOpen());
	CHECK(guard.rejectedProjectionCount() >= 1);

	CHECK(guard.beginSubmission());
	CHECK(guard.checkProjection(d3dProjection, dc::ProjectionKind::Perspective) == dc::Status::Ok);
	CHECK(guard.commitSubmission() == dc::Status::Ok);

	dc::ConventionSubmissionGuard staleGuard;
	staleGuard.initialize(bgfx::RendererType::OpenGL, true, true);
	CHECK(staleGuard.beginSubmission());
	CHECK(staleGuard.checkProjection(glProjection, dc::ProjectionKind::Perspective) == dc::Status::Ok);
	staleGuard.switchBackend(bgfx::RendererType::Vulkan, false, false);
	CHECK(staleGuard.commitSubmission() == dc::Status::BackendChangedDuringCommit);

	dc::ConventionSubmissionGuard badSwitchGuard;
	const dc::ValidationReport badSwitch = badSwitchGuard.initialize(
		bgfx::RendererType::Direct3D11, false, false);
	CHECK(badSwitch.ok);
	const dc::ValidationReport inconsistentSwitch = badSwitchGuard.switchBackend(
		bgfx::RendererType::OpenGL, false, false);
	CHECK(!inconsistentSwitch.ok);
	CHECK(dc::hasStatus(inconsistentSwitch.status, dc::Status::ZRangeMismatch));
	CHECK(dc::hasStatus(inconsistentSwitch.status, dc::Status::YDirectionMismatch));
}

bool runPerformanceGate(bool _enforce)
{
	std::printf("[perf] 1000 projection matrix conversions (gate 5.0 ms)\n");
	constexpr uint32_t kCount = 1000;
	static float sources[kCount][16];

	for (uint32_t ii = 0; ii < kCount; ++ii)
	{
		const float aspect = 1.0f + float(ii % 37) * 0.013f;
		const float fovy = 0.55f + float(ii % 19) * 0.011f;
		dc::makeTestPerspective(sources[ii], fovy, aspect, 0.1f, 100.0f + float(ii % 50)
			, dc::ZRange::MinusOneToOne, dc::YDirection::BottomToTop);
	}

	const dc::MatrixRemap remap = dc::remapBetween(
		bgfx::RendererType::OpenGL, bgfx::RendererType::Direct3D11);
	float output[16] = {};
	volatile float checksum = 0.0f;

	for (uint32_t ii = 0; ii < 128; ++ii)
	{
		dc::convertProjectionMatrix(sources[ii % kCount], output, remap);
	}

	const auto start = std::chrono::steady_clock::now();
	for (uint32_t ii = 0; ii < kCount; ++ii)
	{
		dc::convertProjectionMatrix(sources[ii], output, remap);
		for (uint32_t component = 0; component < 16; ++component)
		{
			checksum += output[component];
		}
	}
	const auto end = std::chrono::steady_clock::now();
	const double milliseconds = std::chrono::duration<double, std::milli>(end - start).count();

	std::printf("       elapsed=%.4f ms checksum=%.1f\n", milliseconds, float(checksum));
	if (milliseconds > 5.0)
	{
		std::printf("       PERF GATE FAILED\n");
		if (_enforce)
		{
			++g_failures;
		}
		return false;
	}

	std::printf("       PERF GATE OK\n");
	return true;
}

} // namespace

int main(int _argc, char** _argv)
{
	bool testOnly = false;
	bool requirePerf = false;
	for (int ii = 1; ii < _argc; ++ii)
	{
		const std::string argument = _argv[ii];
		if ("--test-only" == argument)
		{
			testOnly = true;
		}
		else if ("--require-perf" == argument)
		{
			requirePerf = true;
		}
		else if ("--help" == argument || "-h" == argument)
		{
			std::printf("usage: depth_conventions_check [--test-only] [--require-perf]\n");
			return 0;
		}
	}

	testBackendTable();
	testInitializationValidation();
	testPerspectiveDepthAndYFlip();
	testOrthographicBoundary();
	testMidSubmissionBackendSwitch();

	if (!testOnly)
	{
		runPerformanceGate(requirePerf);
	}

	if (0 == g_failures)
	{
		std::printf("depth_conventions_check: ALL CHECKS PASSED\n");
		return 0;
	}

	std::printf("depth_conventions_check: %d CHECK(S) FAILED\n", g_failures);
	return 1;
}
