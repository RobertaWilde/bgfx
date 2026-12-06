#ifndef BGFX_GEOMETRY_EXPANSION_H_HEADER_GUARD
#define BGFX_GEOMETRY_EXPANSION_H_HEADER_GUARD

#include <bgfx/bgfx.h>

#include <cstddef>
#include <cstdint>

namespace bgfx
{
	namespace geometry
	{
		constexpr uint32_t kExpansionUnlimited = UINT32_MAX;
		constexpr uint64_t kExpansionPerfGateNs = 50ULL * 1000000ULL;

		enum class Status : uint32_t
		{
			Ok = 0,
			NotFound,
			InvalidArgument,
			UnsupportedPlatform,
			CompileLimitExceeded,
			RuntimeLimitExceeded,
			Overflow,
			Degraded,
		};

		const char* statusName(Status _status);

		/// Output topology declared by a geometry shader.
		enum class OutputTopology : uint8_t
		{
			PointList = 0,
			LineList,
			LineStrip,
			TriangleList,
			TriangleStrip,

			Count,
		};

		const char* outputTopologyName(OutputTopology _topology);

		/// Conservative target-platform budgets used by bgfx's driver-timeout guard.
		///
		/// `maxOutputVertices` is the per-invocation API ceiling or the guaranteed
		/// minimum used by the portable table. `maxSubmitOutputPrimitives` is an
		/// additional bgfx safety budget for one submitted draw after input
		/// primitives and draw instances are multiplied in.
		struct PlatformLimits
		{
			bool supported = false;
			uint32_t maxOutputVertices = 0;
			uint32_t maxTotalOutputComponents = 0;
			uint32_t maxSubmitOutputPrimitives = 0;
			const char* name = "Unknown";
		};

		PlatformLimits platformLimits(RendererType::Enum _rendererType);

		/// Maximum number of complete output primitives that `_maxVertices` can form.
		uint32_t outputPrimitiveCapacity(OutputTopology _topology, uint32_t _maxVertices);

		/// Minimum vertices required to emit `_numPrimitives` in `_topology`.
		uint32_t requiredOutputVertices(OutputTopology _topology, uint32_t _numPrimitives);

		/// Number of input primitives represented by `_count` vertices/indices.
		uint32_t inputPrimitiveCount(Topology::Enum _topology, uint32_t _count);

		uint64_t checkedMultiply(uint64_t _a, uint64_t _b, bool* _overflow = nullptr);

		/// Compile-time geometry expansion descriptor.
		struct CompileRequest
		{
			uint32_t shaderKey = 0;
			const char* shaderName = nullptr;
			RendererType::Enum platform = RendererType::Noop;
			Topology::Enum inputPrimitive = Topology::TriList;
			OutputTopology outputPrimitive = OutputTopology::PointList;

			/// Shader-declared `max_vertices` / `maxvertexcount`.
			uint32_t declaredMaxOutputVertices = 0;

			/// Worst-case output primitives produced by one GS invocation for one
			/// input primitive. This is the table's `maxOutput` value.
			uint32_t maxOutputPrimitives = 0;

			/// Optional output components per vertex for the total-components check.
			uint32_t outputComponentsPerVertex = 0;

			/// Geometry-shader invocation count declared by the shader (D3D/SM5 style).
			uint32_t geometryInvocationCount = 1;
		};

		enum class DegradationAction : uint8_t
		{
			None = 0,
			ReduceExpansion,
			ReduceInstances,
			SplitDraw,
			FallbackToNonGeometry,
		};

		struct DegradationPlan
		{
			DegradationAction action = DegradationAction::None;
			uint32_t safeMaxOutputPrimitives = 0;
			uint32_t safeInstances = 1;
			uint32_t safeInputPrimitivesPerBatch = 0;
			uint64_t projectedOutputPrimitives = 0;
			const char* reason = "";
		};

		struct CompileResult
		{
			Status status = Status::InvalidArgument;
			uint32_t platformPrimitiveLimit = 0;
			uint32_t acceptedMaxOutput = 0;
			DegradationPlan degradation;
		};

		/// Pure compile-time validation against an explicit platform profile.
		CompileResult validateCompile(const CompileRequest& _request, const PlatformLimits& _limits);

		/// Runtime observation/planned worst case for one draw submission.
		struct RuntimeSample
		{
			uint32_t shaderKey = 0;
			Topology::Enum inputPrimitive = Topology::TriList;
			uint32_t inputPrimitiveCount = 0;
			uint32_t instanceCount = 1;
			uint32_t geometryInvocationCount = 1;

			/// Actual output primitives from one GS invocation. Zero is legal: a
			/// geometry shader may discard all expansion.
			uint32_t actualOutputPerInvocation = 0;
		};

		struct RuntimeResult
		{
			Status status = Status::NotFound;
			uint32_t maxOutput = 0;
			uint32_t platformPrimitiveLimit = 0;
			uint32_t aggregateLimit = 0;
			uint64_t totalOutputPrimitives = 0;
			DegradationPlan degradation;
		};

		/// One row of the mandatory shader/input/max-output/actual-output table.
		struct ExpansionRow
		{
			uint32_t shaderKey = 0;
			char shaderName[96] = {};
			RendererType::Enum platform = RendererType::Count;
			Topology::Enum inputPrimitive = Topology::Count;
			OutputTopology outputPrimitive = OutputTopology::Count;

			/// Table column: maximum allowed/declared expansion output.
			uint32_t maxOutput = 0;

			/// Table column: latest runtime actual expansion per GS invocation.
			uint32_t actualOutput = 0;

			PlatformLimits limits;

			uint32_t lastInputPrimitiveCount = 0;
			uint32_t lastInstanceCount = 0;
			uint32_t lastGeometryInvocationCount = 1;
			uint64_t lastTotalOutput = 0;
			uint64_t compileChecks = 0;
			uint64_t runtimeChecks = 0;
			uint64_t rejectedChecks = 0;
			Status lastStatus = Status::Ok;
			bool degraded = false;
		};

		struct ValidationReport
		{
			uint32_t shaderCount = 0;
			uint32_t validCount = 0;
			uint32_t invalidCount = 0;
			uint32_t runtimeViolationCount = 0;
			uint64_t elapsedNanoseconds = 0;
			Status firstError = Status::Ok;
			uint32_t firstRowIndex = 0;
			char message[192] = {};
		};

		/// Fixed-key table with O(1) lookup and O(n) whole-table validation.
		class ExpansionTable
		{
		public:
			ExpansionTable();
			explicit ExpansionTable(uint32_t _capacityHint);
			~ExpansionTable();

			ExpansionTable(const ExpansionTable&) = delete;
			ExpansionTable& operator=(const ExpansionTable&) = delete;

			/// Validates and inserts/replaces the compile row using the platform table.
			CompileResult registerCompile(const CompileRequest& _request);

			/// Validates against an explicit platform profile and inserts the row.
			CompileResult registerCompileWithLimits(const CompileRequest& _request, const PlatformLimits& _limits, bool _degraded = false);

			/// Runtime validation. If no row exists, returns Status::NotFound and
			/// leaves normal non-geometry draws untouched.
			RuntimeResult validateRuntime(const RuntimeSample& _sample);

			/// Validates every table row's compile invariant and latest runtime state.
			ValidationReport validateTable() const;

			const ExpansionRow* find(uint32_t _shaderKey, Topology::Enum _inputPrimitive) const;
			bool remove(uint32_t _shaderKey, Topology::Enum _inputPrimitive);
			uint32_t removeShader(uint32_t _shaderKey);
			void clear();

			uint32_t size() const;
			const ExpansionRow& operator[](uint32_t _index) const;
			const ExpansionRow* rows() const;

			uint64_t acceptedCompiles() const;
			uint64_t rejectedCompiles() const;
			uint64_t acceptedRuntime() const;
			uint64_t rejectedRuntime() const;

		private:
			struct LookupKey
			{
				uint64_t value;
			};

			uint64_t makeKey(uint32_t _shaderKey, Topology::Enum _inputPrimitive) const;
			int32_t findIndex(uint64_t _key) const;
			RuntimeResult validateRow(ExpansionRow& _row, const RuntimeSample& _sample) const;
			ValidationReport validateTableInternal(bool _measure) const;

			struct Impl;
			Impl* m_impl;
		};

		ExpansionTable& expansionTable();

		/// Builds a deterministic degradation plan for a failed runtime sample.
		DegradationPlan makeRuntimeDegradationPlan(const ExpansionRow& _row, const RuntimeSample& _sample, uint64_t _total);

		/// Parses the compact metadata marker used by shader sources/tests:
		/// `// BGFX_GEOMETRY_EXPANSION key=12 input=triangles output=point ...`
		bool parseManifest(const char* _source, size_t _sourceSize, CompileRequest* _request, char* _error, size_t _errorSize);

	} // namespace geometry
} // namespace bgfx

#endif // BGFX_GEOMETRY_EXPANSION_H_HEADER_GUARD
