#include <bgfx/geometry_expansion.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace bgfx;
using namespace bgfx::geometry;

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
	#define CHECK_NE(_actual, _expected) check((_actual) != (_expected), __FILE__, __LINE__, #_actual " != " #_expected)

	template<typename ActualT, typename ExpectedT>
	void checkEqual(ActualT _actual, ExpectedT _expected, const char* _file, int _line, const char* _expression)
	{
		++g_checks;
		if (!(_actual == _expected))
		{
			++g_failures;
			std::printf("FAIL %s:%d: %s -> %llu != %llu\n"
				, _file, _line, _expression
				, static_cast<unsigned long long>(_actual)
				, static_cast<unsigned long long>(_expected)
				);
		}
	}

	#define CHECK_EQ(_actual, _expected) \
		checkEqual((_actual), (_expected), __FILE__, __LINE__, #_actual " == " #_expected)

	CompileRequest makeRequest(
		uint32_t _key
		, RendererType::Enum _platform
		, Topology::Enum _input
		, OutputTopology _output
		, uint32_t _declaredVertices
		, uint32_t _maxPrimitives
	)
	{
		CompileRequest request;
		request.shaderKey = _key;
		request.shaderName = "boundary-shader";
		request.platform = _platform;
		request.inputPrimitive = _input;
		request.outputPrimitive = _output;
		request.declaredMaxOutputVertices = _declaredVertices;
		request.maxOutputPrimitives = _maxPrimitives;
		request.outputComponentsPerVertex = 0;
		request.geometryInvocationCount = 1;
		return request;
	}

	void testPlatformTableAndTopologyMath()
	{
		const PlatformLimits d3d11 = platformLimits(RendererType::Direct3D11);
		const PlatformLimits d3d12 = platformLimits(RendererType::Direct3D12);
		const PlatformLimits vulkan = platformLimits(RendererType::Vulkan);
		const PlatformLimits gles = platformLimits(RendererType::OpenGLES);
		const PlatformLimits metal = platformLimits(RendererType::Metal);
		const PlatformLimits webgpu = platformLimits(RendererType::WebGPU);

		CHECK(d3d11.supported);
		CHECK(d3d12.supported);
		CHECK(vulkan.supported);
		CHECK(gles.supported);
		CHECK(!metal.supported);
		CHECK(!webgpu.supported);
		CHECK_EQ(d3d11.maxOutputVertices, 1024u);
		CHECK_EQ(d3d12.maxOutputVertices, 1024u);
		CHECK_EQ(vulkan.maxOutputVertices, 256u);
		CHECK_EQ(gles.maxOutputVertices, 256u);
		CHECK_EQ(platformLimits(RendererType::OpenGL).maxOutputVertices, 1024u);

		CHECK_EQ(outputPrimitiveCapacity(OutputTopology::PointList, 1024), 1024u);
		CHECK_EQ(outputPrimitiveCapacity(OutputTopology::LineList, 1024), 512u);
		CHECK_EQ(outputPrimitiveCapacity(OutputTopology::TriangleList, 1024), 341u);
		CHECK_EQ(outputPrimitiveCapacity(OutputTopology::LineStrip, 256), 255u);
		CHECK_EQ(outputPrimitiveCapacity(OutputTopology::TriangleStrip, 256), 254u);
		CHECK_EQ(outputPrimitiveCapacity(OutputTopology::TriangleStrip, 2), 0u);

		CHECK_EQ(requiredOutputVertices(OutputTopology::PointList, 64), 64u);
		CHECK_EQ(requiredOutputVertices(OutputTopology::LineList, 64), 128u);
		CHECK_EQ(requiredOutputVertices(OutputTopology::TriangleList, 64), 192u);
		CHECK_EQ(requiredOutputVertices(OutputTopology::LineStrip, 64), 65u);
		CHECK_EQ(requiredOutputVertices(OutputTopology::TriangleStrip, 64), 66u);

		CHECK_EQ(inputPrimitiveCount(Topology::TriList, 3072), 1024u);
		CHECK_EQ(inputPrimitiveCount(Topology::TriStrip, 100), 98u);
		CHECK_EQ(inputPrimitiveCount(Topology::LineList, 256), 128u);
		CHECK_EQ(inputPrimitiveCount(Topology::LineStrip, 10), 9u);
		CHECK_EQ(inputPrimitiveCount(Topology::PointList, 4096), 4096u);

		bool overflow = false;
		CHECK_EQ(checkedMultiply(UINT64_MAX, 2ull, &overflow), UINT64_MAX);
		CHECK(overflow);
		CHECK_EQ(checkedMultiply(UINT32_MAX, UINT32_MAX, &overflow), uint64_t(UINT32_MAX) * UINT32_MAX);
		CHECK(!overflow);
		CHECK_EQ(checkedMultiply(3, 4, &overflow), 12ull);
		CHECK(!overflow);
	}

	void testCompileBoundariesAndPlatformVariation()
	{
		const PlatformLimits small{ true, 128, 1024, 1000000, "test-small" };
		CompileRequest atLimit = makeRequest(1, RendererType::Vulkan, Topology::TriList, OutputTopology::PointList, 128, 128);
		CompileResult ok = validateCompile(atLimit, small);
		CHECK_EQ(static_cast<uint32_t>(ok.status), static_cast<uint32_t>(Status::Ok));
		CHECK_EQ(ok.platformPrimitiveLimit, 128u);
		CHECK_EQ(ok.acceptedMaxOutput, 128u);

		CompileRequest overLimit = makeRequest(2, RendererType::Vulkan, Topology::TriList, OutputTopology::PointList, 129, 129);
		CompileResult rejected = validateCompile(overLimit, small);
		CHECK_EQ(static_cast<uint32_t>(rejected.status), static_cast<uint32_t>(Status::CompileLimitExceeded));
		CHECK_EQ(static_cast<uint32_t>(rejected.degradation.action), static_cast<uint32_t>(DegradationAction::ReduceExpansion));
		CHECK_EQ(rejected.degradation.safeMaxOutputPrimitives, 128u);

		CompileRequest zeroOutput = makeRequest(3, RendererType::Vulkan, Topology::TriList, OutputTopology::PointList, 0, 0);
		CompileResult zeroResult = validateCompile(zeroOutput, platformLimits(RendererType::Vulkan));
		CHECK_EQ(static_cast<uint32_t>(zeroResult.status), static_cast<uint32_t>(Status::Ok));
		CHECK_EQ(zeroResult.acceptedMaxOutput, 0u);

		CompileRequest unsupported = makeRequest(4, RendererType::Metal, Topology::TriList, OutputTopology::TriangleList, 3, 1);
		CompileResult unsupportedResult = validateCompile(unsupported, platformLimits(RendererType::Metal));
		CHECK_EQ(static_cast<uint32_t>(unsupportedResult.status), static_cast<uint32_t>(Status::UnsupportedPlatform));
		CHECK_EQ(static_cast<uint32_t>(unsupportedResult.degradation.action), static_cast<uint32_t>(DegradationAction::FallbackToNonGeometry));

		ExpansionTable table(16);
		CompileRequest d3d512 = makeRequest(10, RendererType::Direct3D11, Topology::TriList, OutputTopology::PointList, 512, 512);
		CompileResult d3dResult = table.registerCompile(d3d512);
		CHECK_EQ(static_cast<uint32_t>(d3dResult.status), static_cast<uint32_t>(Status::Ok));
		CHECK_NE(table.find(10, Topology::TriList), nullptr);
		CHECK_EQ(table.find(10, Topology::TriList)->maxOutput, 512u);

		CompileRequest vulkan512 = makeRequest(11, RendererType::Vulkan, Topology::TriList, OutputTopology::PointList, 512, 512);
		CompileResult vulkanReject = table.registerCompile(vulkan512);
		CHECK_EQ(static_cast<uint32_t>(vulkanReject.status), static_cast<uint32_t>(Status::CompileLimitExceeded));
		CHECK_EQ(table.size(), 1u);
		CHECK_EQ(table.rejectedCompiles(), 1u);

		CompileResult degraded = table.registerCompileWithLimits(
			vulkan512
		,	platformLimits(RendererType::Vulkan)
		,	true
		);
		CHECK_EQ(static_cast<uint32_t>(degraded.status), static_cast<uint32_t>(Status::Degraded));
		const ExpansionRow* degradedRow = table.find(11, Topology::TriList);
		CHECK(degradedRow != nullptr);
		CHECK_EQ(degradedRow->maxOutput, 256u);
		CHECK(degradedRow->degraded);

		CHECK(table.remove(10, Topology::TriList));
		CHECK(!table.remove(10, Topology::TriList));
		CHECK_EQ(table.size(), 1u);
		CHECK_EQ(table.removeShader(11), 1u);
		CHECK_EQ(table.size(), 0u);
		CHECK_EQ(table.removeShader(11), 0u);
	}

	void testRuntimeZeroAndExactLimit()
	{
		ExpansionTable table(8);
		const CompileRequest request = makeRequest(100, RendererType::Noop, Topology::PointList, OutputTopology::PointList, 64, 64);
		const CompileResult compiled = table.registerCompile(request);
		CHECK_EQ(static_cast<uint32_t>(compiled.status), static_cast<uint32_t>(Status::Ok));

		RuntimeSample zero;
		zero.shaderKey = 100;
		zero.inputPrimitive = Topology::PointList;
		zero.inputPrimitiveCount = 1000;
		zero.instanceCount = 4;
		zero.actualOutputPerInvocation = 0;
		RuntimeResult zeroResult = table.validateRuntime(zero);
		CHECK_EQ(static_cast<uint32_t>(zeroResult.status), static_cast<uint32_t>(Status::Ok));
		CHECK_EQ(zeroResult.totalOutputPrimitives, 0ull);
		CHECK_EQ(table.find(100, Topology::PointList)->actualOutput, 0u);

		RuntimeSample atMax = zero;
		atMax.inputPrimitiveCount = 1;
		atMax.instanceCount = 1;
		atMax.actualOutputPerInvocation = 64;
		RuntimeResult atMaxResult = table.validateRuntime(atMax);
		CHECK_EQ(static_cast<uint32_t>(atMaxResult.status), static_cast<uint32_t>(Status::Ok));
		CHECK_EQ(atMaxResult.totalOutputPrimitives, 64ull);
		CHECK_EQ(table.find(100, Topology::PointList)->actualOutput, 64u);

		RuntimeSample overMax = atMax;
		overMax.actualOutputPerInvocation = 65;
		RuntimeResult overResult = table.validateRuntime(overMax);
		CHECK_EQ(static_cast<uint32_t>(overResult.status), static_cast<uint32_t>(Status::RuntimeLimitExceeded));
		CHECK_EQ(static_cast<uint32_t>(overResult.degradation.action), static_cast<uint32_t>(DegradationAction::ReduceExpansion));
		CHECK_EQ(overResult.degradation.safeMaxOutputPrimitives, 64u);
		CHECK_EQ(table.rejectedRuntime(), 1u);

		const ValidationReport report = table.validateTable();
		CHECK_EQ(report.shaderCount, 1u);
		CHECK_EQ(report.invalidCount, 1u);
		CHECK(report.firstError == Status::RuntimeLimitExceeded);
	}

	void testPlatformRuntimeDifference()
	{
		ExpansionTable table(8);
		CHECK_EQ(static_cast<uint32_t>(table.registerCompile(
			makeRequest(201, RendererType::Direct3D11, Topology::TriList, OutputTopology::PointList, 512, 512)
		).status), static_cast<uint32_t>(Status::Ok));
		CHECK_EQ(static_cast<uint32_t>(table.registerCompileWithLimits(
			makeRequest(202, RendererType::Vulkan, Topology::TriList, OutputTopology::PointList, 512, 512)
		,	platformLimits(RendererType::Vulkan)
		,	true
		).status), static_cast<uint32_t>(Status::Degraded));

		RuntimeSample sample;
		sample.inputPrimitive = Topology::TriList;
		sample.inputPrimitiveCount = 1;
		sample.instanceCount = 1;
		sample.actualOutputPerInvocation = 300;

		sample.shaderKey = 201;
		RuntimeResult d3d = table.validateRuntime(sample);
		CHECK_EQ(static_cast<uint32_t>(d3d.status), static_cast<uint32_t>(Status::Ok));

		sample.shaderKey = 202;
		RuntimeResult vulkan = table.validateRuntime(sample);
		CHECK_EQ(static_cast<uint32_t>(vulkan.status), static_cast<uint32_t>(Status::RuntimeLimitExceeded));
		CHECK_EQ(vulkan.maxOutput, 256u);
		CHECK_EQ(vulkan.platformPrimitiveLimit, 256u);
	}

	void testInstancingAmplificationAndDegradation()
	{
		ExpansionTable table(16);
		CompileRequest request = makeRequest(
			72129
		,	RendererType::Vulkan
		,	Topology::TriList
		,	OutputTopology::PointList
		,	256
		,	256
		);
		request.shaderName = "geometry-particle-expansion";
		CHECK_EQ(static_cast<uint32_t>(table.registerCompile(request).status), static_cast<uint32_t>(Status::Ok));

		RuntimeSample exact;
		exact.shaderKey = 72129;
		exact.inputPrimitive = Topology::TriList;
		exact.inputPrimitiveCount = 1024;
		exact.instanceCount = 4;
		exact.actualOutputPerInvocation = 256;
		RuntimeResult exactResult = table.validateRuntime(exact);
		CHECK_EQ(static_cast<uint32_t>(exactResult.status), static_cast<uint32_t>(Status::Ok));
		CHECK_EQ(exactResult.totalOutputPrimitives, 1048576ull);
		CHECK_EQ(exactResult.aggregateLimit, 1048576u);

		RuntimeSample tooManyInstances = exact;
		tooManyInstances.instanceCount = 5;
		RuntimeResult rejected = table.validateRuntime(tooManyInstances);
		CHECK_EQ(static_cast<uint32_t>(rejected.status), static_cast<uint32_t>(Status::RuntimeLimitExceeded));
		CHECK_EQ(rejected.totalOutputPrimitives, 1310720ull);
		CHECK_EQ(static_cast<uint32_t>(rejected.degradation.action), static_cast<uint32_t>(DegradationAction::ReduceInstances));
		CHECK_EQ(rejected.degradation.safeInstances, 4u);

		tooManyInstances.instanceCount = rejected.degradation.safeInstances;
		RuntimeResult degradedRun = table.validateRuntime(tooManyInstances);
		CHECK_EQ(static_cast<uint32_t>(degradedRun.status), static_cast<uint32_t>(Status::Ok));
		CHECK_EQ(degradedRun.totalOutputPrimitives, 1048576ull);

		ExpansionTable splitTable(8);
		CHECK_EQ(static_cast<uint32_t>(splitTable.registerCompile(
			makeRequest(72130, RendererType::Vulkan, Topology::TriList, OutputTopology::PointList, 64, 64)
		).status), static_cast<uint32_t>(Status::Ok));

		RuntimeSample splitSample;
		splitSample.shaderKey = 72130;
		splitSample.inputPrimitive = Topology::TriList;
		splitSample.inputPrimitiveCount = 100000;
		splitSample.instanceCount = 1;
		splitSample.actualOutputPerInvocation = 64;
		RuntimeResult splitRejected = splitTable.validateRuntime(splitSample);
		CHECK_EQ(static_cast<uint32_t>(splitRejected.status), static_cast<uint32_t>(Status::RuntimeLimitExceeded));
		CHECK_EQ(static_cast<uint32_t>(splitRejected.degradation.action), static_cast<uint32_t>(DegradationAction::SplitDraw));
		CHECK_EQ(splitRejected.degradation.safeInputPrimitivesPerBatch, 16384u);

		uint32_t remaining = splitSample.inputPrimitiveCount;
		uint32_t batches = 0;
		bool allBatchesAccepted = true;
		while (remaining > 0)
		{
			const uint32_t batchCount = std::min(remaining, splitRejected.degradation.safeInputPrimitivesPerBatch);
			splitSample.inputPrimitiveCount = batchCount;
			RuntimeResult batchResult = splitTable.validateRuntime(splitSample);
			if (Status::Ok != batchResult.status)
			{
				allBatchesAccepted = false;
			}
			remaining -= batchCount;
			++batches;
		}
		CHECK(allBatchesAccepted);
		CHECK_EQ(batches, 7u);

		ExpansionTable overflowTable(4);
		const PlatformLimits hugeProfile{ true, UINT32_MAX, UINT32_MAX, UINT32_MAX, "overflow-test" };
		CompileRequest hugeRequest = makeRequest(72131, RendererType::Noop, Topology::TriList, OutputTopology::PointList, UINT32_MAX, UINT32_MAX);
		CHECK_EQ(static_cast<uint32_t>(overflowTable.registerCompileWithLimits(hugeRequest, hugeProfile, false).status)
			, static_cast<uint32_t>(Status::Ok));
		RuntimeSample overflowSample;
		overflowSample.shaderKey = 72131;
		overflowSample.inputPrimitive = Topology::TriList;
		overflowSample.inputPrimitiveCount = UINT32_MAX;
		overflowSample.instanceCount = UINT32_MAX;
		overflowSample.actualOutputPerInvocation = UINT32_MAX;
		RuntimeResult overflowResult = overflowTable.validateRuntime(overflowSample);
		CHECK_EQ(static_cast<uint32_t>(overflowResult.status), static_cast<uint32_t>(Status::Overflow));
	}

	void testManifestParser()
	{
		const char* manifest =
			"// BGFX_GEOMETRY_EXPANSION key=42 input=triangles output=triangle_strip "
			"platform=vulkan max_vertices=256 max_output=64 components=4 invocations=1\n";
		CompileRequest request;
		char error[256] = {};
		CHECK(parseManifest(manifest, std::strlen(manifest), &request, error, sizeof(error)));
		CHECK_EQ(request.shaderKey, 42u);
		CHECK(request.inputPrimitive == Topology::TriList);
		CHECK(request.outputPrimitive == OutputTopology::TriangleStrip);
		CHECK(request.platform == RendererType::Vulkan);
		CHECK_EQ(request.declaredMaxOutputVertices, 256u);
		CHECK_EQ(request.maxOutputPrimitives, 64u);
		CHECK_EQ(request.outputComponentsPerVertex, 4u);

		CompileResult result = validateCompile(request, platformLimits(RendererType::Vulkan));
		CHECK_EQ(static_cast<uint32_t>(result.status), static_cast<uint32_t>(Status::Ok));

		const char* bad = "// no marker\n";
		CompileRequest badRequest;
		CHECK(!parseManifest(bad, std::strlen(bad), &badRequest, error, sizeof(error)));
		CHECK(error[0] != '\0');
	}

	void testGlobalTableLifecycle()
	{
		ExpansionTable& table = expansionTable();
		table.clear();

		const CompileRequest request = makeRequest(
			0x72129u
		,	RendererType::Noop
		,	Topology::PointList
		,	OutputTopology::PointList
		,	8
		,	8
		);
		CHECK_EQ(static_cast<uint32_t>(table.registerCompile(request).status), static_cast<uint32_t>(Status::Ok));

		RuntimeSample sample;
		sample.shaderKey = 0x72129u;
		sample.inputPrimitive = Topology::PointList;
		sample.inputPrimitiveCount = 3;
		sample.instanceCount = 2;
		sample.actualOutputPerInvocation = 8;
		const RuntimeResult result = table.validateRuntime(sample);
		CHECK_EQ(static_cast<uint32_t>(result.status), static_cast<uint32_t>(Status::Ok));
		CHECK_EQ(result.totalOutputPrimitives, 48ull);

		CHECK_EQ(table.removeShader(0x72129u), 1u);
		CHECK_EQ(table.size(), 0u);
		table.clear();
	}

	bool runPerformanceGate()
	{
		ExpansionTable table(1024);
		for (uint32_t ii = 0; ii < 1000; ++ii)
		{
			CompileRequest request = makeRequest(
				1000u + ii
			,	RendererType::Direct3D11
			,	Topology::TriList
			,	OutputTopology::PointList
			,	256
			,	1u + (ii % 256u)
			);
			request.shaderName = "perf-geometry-shader";
			const CompileResult result = table.registerCompile(request);
			if (Status::Ok != result.status)
			{
				std::printf("PERF setup failed at %u: %s\n", ii, statusName(result.status));
				return false;
			}
		}

		if (table.size() != 1000)
		{
			std::printf("PERF setup size=%u\n", table.size());
			return false;
		}

		std::vector<uint64_t> samples;
		samples.reserve(20);
		ValidationReport report;
		for (uint32_t repeat = 0; repeat < 20; ++repeat)
		{
			report = table.validateTable();
			samples.push_back(report.elapsedNanoseconds);
			if (report.shaderCount != 1000 || report.validCount != 1000 || report.invalidCount != 0)
			{
				std::printf("PERF validation report failed: valid=%u invalid=%u message=%s\n"
					, report.validCount, report.invalidCount, report.message);
				return false;
			}
		}

		std::sort(samples.begin(), samples.end());
		const uint64_t best = samples.front();
		const uint64_t median = samples[samples.size() / 2];
		const uint64_t worst = samples.back();
		const double bestMs = double(best) / 1000000.0;
		const double medianMs = double(median) / 1000000.0;
		const double worstMs = double(worst) / 1000000.0;
		std::printf("PERF validateTable(1000 shaders): best=%.3f ms median=%.3f ms worst=%.3f ms; gate=50 ms\n"
			, bestMs, medianMs, worstMs);

		const bool passed = worst < kExpansionPerfGateNs;
		std::printf("PERF %s\n", passed ? "PASS" : "FAIL");
		return passed;
	}

	int runCorrectness()
	{
		testPlatformTableAndTopologyMath();
		testCompileBoundariesAndPlatformVariation();
		testRuntimeZeroAndExactLimit();
		testPlatformRuntimeDifference();
		testInstancingAmplificationAndDegradation();
		testManifestParser();
		testGlobalTableLifecycle();

		std::printf("Geometry expansion checks: %d checks, %d failures\n", g_checks, g_failures);
		return g_failures == 0 ? 0 : 1;
	}
} // namespace

int main(int _argc, char** _argv)
{
	bool testOnly = false;
	bool requirePerf = false;
	for (int ii = 1; ii < _argc; ++ii)
	{
		if (0 == std::strcmp(_argv[ii], "--test-only"))
		{
			testOnly = true;
		}
		else if (0 == std::strcmp(_argv[ii], "--require-perf"))
		{
			requirePerf = true;
		}
	}

	const int correctness = runCorrectness();
	if (correctness != 0)
	{
		return correctness;
	}

	if (testOnly)
	{
		std::printf("CORRECTNESS PASS\n");
		return 0;
	}

	const bool perfPassed = runPerformanceGate();
	if (requirePerf && !perfPassed)
	{
		return 1;
	}

	std::printf("ALL GEOMETRY EXPANSION CHECKS PASSED\n");
	return perfPassed ? 0 : 1;
}
