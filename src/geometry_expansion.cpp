#include <bgfx/geometry_expansion.h>

#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace bgfx
{
	namespace geometry
	{
		const char* statusName(Status _status)
		{
			switch (_status)
			{
			case Status::Ok:                    return "Ok";
			case Status::NotFound:              return "NotFound";
			case Status::InvalidArgument:       return "InvalidArgument";
			case Status::UnsupportedPlatform:   return "UnsupportedPlatform";
			case Status::CompileLimitExceeded:  return "CompileLimitExceeded";
			case Status::RuntimeLimitExceeded:  return "RuntimeLimitExceeded";
			case Status::Overflow:              return "Overflow";
			case Status::Degraded:              return "Degraded";
			}
			return "Unknown";
		}

		const char* outputTopologyName(OutputTopology _topology)
		{
			switch (_topology)
			{
			case OutputTopology::PointList:      return "point_list";
			case OutputTopology::LineList:       return "line_list";
			case OutputTopology::LineStrip:      return "line_strip";
			case OutputTopology::TriangleList:   return "triangle_list";
			case OutputTopology::TriangleStrip:  return "triangle_strip";
			case OutputTopology::Count:          break;
			}
			return "unknown";
		}

		PlatformLimits platformLimits(RendererType::Enum _rendererType)
		{
			static const PlatformLimits s_limits[RendererType::Count] =
			{
				// Noop: deterministic headless/software guard used by tests and Noop backend.
				{ true,  256,   1024, 262144,  "Noop/headless" },
				// AGC is a console target; use the conservative portable GS budget.
				{ true,  1024,  16384, 1048576, "AGC" },
				// Direct3D 11 GS: maxvertexcount is at most 1024 vertices per invocation.
				{ true,  1024,  1024,  1048576, "Direct3D 11" },
				// Direct3D 12 retains the same classic GS output vertex ceiling.
				{ true,  1024,  1024,  1048576, "Direct3D 12" },
				// GNM console path.
				{ true,  1024,  16384, 1048576, "GNM" },
				// Metal does not expose the classic geometry-shader stage in bgfx's path.
				{ false, 0,     0,     0,       "Metal (classic geometry stage unsupported)" },
				// NVN console path.
				{ true,  1024,  16384, 1048576, "NVN" },
				// OpenGL ES 3.2 geometry support uses the conservative 256-vertex minimum.
				{ true,  256,   1024,  262144,  "OpenGL ES 3.2" },
				// Desktop OpenGL 4.3 target.
				{ true,  1024,  1024,  1048576, "OpenGL 4.3" },
				// Vulkan portable baseline uses the required minimum maxGeometryOutputVertices.
				{ true,  256,   1024,  1048576, "Vulkan (guaranteed minimum)" },
				// WebGPU/WGSL has no classic geometry shader stage.
				{ false, 0,     0,     0,       "WebGPU (geometry stage unsupported)" },
			};

			const uint32_t index = uint32_t(_rendererType);
			if (index < uint32_t(RendererType::Count) )
			{
				return s_limits[index];
			}

			return PlatformLimits{};
		}

		uint32_t outputPrimitiveCapacity(OutputTopology _topology, uint32_t _maxVertices)
		{
			switch (_topology)
			{
			case OutputTopology::PointList:
				return _maxVertices;
			case OutputTopology::LineList:
				return _maxVertices / 2u;
			case OutputTopology::TriangleList:
				return _maxVertices / 3u;
			case OutputTopology::LineStrip:
				return _maxVertices > 0 ? _maxVertices - 1u : 0u;
			case OutputTopology::TriangleStrip:
				return _maxVertices >= 3u ? _maxVertices - 2u : 0u;
			case OutputTopology::Count:
				break;
			}
			return 0;
		}

		uint32_t requiredOutputVertices(OutputTopology _topology, uint32_t _numPrimitives)
		{
			uint64_t required = 0;
			switch (_topology)
			{
			case OutputTopology::PointList:
				required = uint64_t(_numPrimitives);
				break;
			case OutputTopology::LineList:
				required = uint64_t(_numPrimitives) * 2u;
				break;
			case OutputTopology::TriangleList:
				required = uint64_t(_numPrimitives) * 3u;
				break;
			case OutputTopology::LineStrip:
				required = _numPrimitives == 0 ? 0 : uint64_t(_numPrimitives) + 1u;
				break;
			case OutputTopology::TriangleStrip:
				required = _numPrimitives == 0 ? 0 : uint64_t(_numPrimitives) + 2u;
				break;
			case OutputTopology::Count:
				break;
			}
			return required > UINT32_MAX ? UINT32_MAX : uint32_t(required);
		}

		uint32_t inputPrimitiveCount(Topology::Enum _topology, uint32_t _count)
		{
			switch (_topology)
			{
			case Topology::TriList:
				return _count / 3u;
			case Topology::TriStrip:
				return _count >= 2u ? _count - 2u : 0u;
			case Topology::LineList:
				return _count / 2u;
			case Topology::LineStrip:
				return _count >= 1u ? _count - 1u : 0u;
			case Topology::PointList:
				return _count;
		case Topology::Count:
			break;
			}
			return 0;
		}

		uint64_t checkedMultiply(uint64_t _a, uint64_t _b, bool* _overflow)
		{
			if (_overflow != nullptr)
			{
				*_overflow = false;
			}

			if (_a != 0 && _b > UINT64_MAX / _a)
			{
				if (_overflow != nullptr)
				{
					*_overflow = true;
				}
				return UINT64_MAX;
			}

			return _a * _b;
		}

		CompileResult validateCompile(const CompileRequest& _request, const PlatformLimits& _limits)
		{
			CompileResult result;

			if (uint32_t(_request.inputPrimitive) >= uint32_t(Topology::Count)
			||  uint32_t(_request.outputPrimitive) >= uint32_t(OutputTopology::Count)
			||  0 == _request.geometryInvocationCount)
			{
				result.status = Status::InvalidArgument;
				result.degradation.action = DegradationAction::FallbackToNonGeometry;
				result.degradation.reason = "Invalid geometry expansion descriptor.";
				return result;
			}

			if (!_limits.supported)
			{
				result.status = Status::UnsupportedPlatform;
				result.degradation.action = DegradationAction::FallbackToNonGeometry;
				result.degradation.safeMaxOutputPrimitives = 0;
				result.degradation.reason = _limits.name;
				return result;
			}

			const uint32_t primitiveLimit = outputPrimitiveCapacity(
				_request.outputPrimitive
			,	_limits.maxOutputVertices
			);
			result.platformPrimitiveLimit = primitiveLimit;

			if (0 == _limits.maxOutputVertices || 0 == primitiveLimit)
			{
				result.status = Status::InvalidArgument;
				result.degradation.action = DegradationAction::FallbackToNonGeometry;
				result.degradation.reason = "Platform profile has no usable geometry output capacity.";
				return result;
			}

			if (_request.maxOutputPrimitives > primitiveLimit)
			{
				result.status = Status::CompileLimitExceeded;
				result.degradation.action = DegradationAction::ReduceExpansion;
				result.degradation.safeMaxOutputPrimitives = primitiveLimit;
				result.degradation.projectedOutputPrimitives = _request.maxOutputPrimitives;
				result.degradation.reason = "Declared output primitive expansion exceeds the target platform limit.";
				return result;
			}

			if (_request.declaredMaxOutputVertices > _limits.maxOutputVertices)
			{
				result.status = Status::CompileLimitExceeded;
				result.degradation.action = DegradationAction::ReduceExpansion;
				result.degradation.safeMaxOutputPrimitives = primitiveLimit;
				result.degradation.reason = "Declared maximum output vertex count exceeds the target platform limit.";
				return result;
			}

			const uint32_t requiredVertices = requiredOutputVertices(
				_request.outputPrimitive
			,	_request.maxOutputPrimitives
			);
			if (_request.maxOutputPrimitives > 0
			&&  requiredVertices > _request.declaredMaxOutputVertices)
			{
				result.status = Status::InvalidArgument;
				result.degradation.action = DegradationAction::ReduceExpansion;
				result.degradation.safeMaxOutputPrimitives = primitiveLimit;
				result.degradation.reason = "maxOutputPrimitives cannot fit in declaredMaxOutputVertices.";
				return result;
			}

			if (_request.outputComponentsPerVertex > 0
			&&  _limits.maxTotalOutputComponents > 0)
			{
				const uint64_t totalComponents = uint64_t(_request.outputComponentsPerVertex)
					* uint64_t(_request.declaredMaxOutputVertices);
				if (totalComponents > uint64_t(_limits.maxTotalOutputComponents) )
				{
					result.status = Status::CompileLimitExceeded;
					result.degradation.action = DegradationAction::ReduceExpansion;
					result.degradation.safeMaxOutputPrimitives = primitiveLimit;
					result.degradation.reason = "Geometry output total component budget exceeded.";
					return result;
				}
			}

			result.status = Status::Ok;
			result.acceptedMaxOutput = _request.maxOutputPrimitives;
			return result;
		}

		DegradationPlan makeRuntimeDegradationPlan(
			const ExpansionRow& _row
		,	const RuntimeSample& _sample
		,	uint64_t _total
		)
		{
			DegradationPlan plan;
			plan.projectedOutputPrimitives = _total;

			const uint32_t platformCap = outputPrimitiveCapacity(
				_row.outputPrimitive
			,	_row.limits.maxOutputVertices
			);
			const uint32_t perInvocationCap = std::min(_row.maxOutput, platformCap);

			if (_sample.actualOutputPerInvocation > _row.maxOutput
			||  _sample.actualOutputPerInvocation > platformCap)
			{
				plan.action = DegradationAction::ReduceExpansion;
				plan.safeMaxOutputPrimitives = perInvocationCap;
				plan.reason = "Runtime actual expansion exceeds the shader or platform per-invocation cap.";
				return plan;
			}

			if (_total > _row.limits.maxSubmitOutputPrimitives)
			{
				bool overflow = false;
				const uint64_t workPerInstance = checkedMultiply(
					checkedMultiply(_sample.actualOutputPerInvocation, _sample.geometryInvocationCount, &overflow)
				,	_sample.inputPrimitiveCount
				,	&overflow
				);
				const uint64_t aggregate = _row.limits.maxSubmitOutputPrimitives;

				if (!overflow && workPerInstance > 0 && workPerInstance <= aggregate)
				{
					plan.action = DegradationAction::ReduceInstances;
					plan.safeInstances = uint32_t(std::min(
						uint64_t(_sample.instanceCount)
					,	aggregate / workPerInstance
					) );
					plan.reason = "Reduce draw instances so the amplified submission stays below the guard budget.";
					return plan;
				}

				const uint64_t workPerInputAcrossInstances = checkedMultiply(
					checkedMultiply(_sample.actualOutputPerInvocation, _sample.geometryInvocationCount, &overflow)
				,	_sample.instanceCount
				,	&overflow
				);
				if (!overflow && workPerInputAcrossInstances > 0 && workPerInputAcrossInstances <= aggregate)
				{
					plan.action = DegradationAction::SplitDraw;
					plan.safeInputPrimitivesPerBatch = uint32_t(aggregate / workPerInputAcrossInstances);
					plan.safeInstances = _sample.instanceCount;
					plan.reason = "Split the input primitive range into smaller draw batches.";
					return plan;
				}

				const uint64_t expansionFactor = checkedMultiply(
					checkedMultiply(_sample.geometryInvocationCount, _sample.inputPrimitiveCount, &overflow)
				,	_sample.instanceCount
				,	&overflow
				);
				if (!overflow && expansionFactor > 0)
				{
					const uint64_t safeExpansion = aggregate / expansionFactor;
					if (safeExpansion > 0)
					{
						plan.action = DegradationAction::ReduceExpansion;
						plan.safeMaxOutputPrimitives = uint32_t(std::min(
							uint64_t(perInvocationCap)
						,	safeExpansion
						) );
						plan.reason = "Reduce per-primitive expansion before resubmitting the same draw.";
						return plan;
					}
				}

				plan.action = DegradationAction::FallbackToNonGeometry;
				plan.reason = "The amplified geometry workload cannot fit the platform guard; use the non-geometry fallback.";
				return plan;
			}

			plan.action = DegradationAction::None;
			plan.reason = "No degradation required.";
			return plan;
		}

		struct ExpansionTable::Impl
		{
			std::vector<ExpansionRow> rows;
			std::unordered_map<uint64_t, uint32_t> index;
			uint64_t acceptedCompiles = 0;
			uint64_t rejectedCompiles = 0;
			uint64_t acceptedRuntime = 0;
			uint64_t rejectedRuntime = 0;
		};

		ExpansionTable::ExpansionTable()
			: m_impl(new Impl)
		{
		}

		ExpansionTable::ExpansionTable(uint32_t _capacityHint)
			: m_impl(new Impl)
		{
			m_impl->rows.reserve(_capacityHint);
			m_impl->index.reserve(uint64_t(_capacityHint) * 2u + 1u);
		}

		ExpansionTable::~ExpansionTable()
		{
			delete m_impl;
		}

		uint64_t ExpansionTable::makeKey(uint32_t _shaderKey, Topology::Enum _inputPrimitive) const
		{
			return (uint64_t(_shaderKey) << 32) | uint64_t(uint32_t(_inputPrimitive));
		}

		int32_t ExpansionTable::findIndex(uint64_t _key) const
		{
			auto it = m_impl->index.find(_key);
			return it == m_impl->index.end() ? -1 : int32_t(it->second);
		}

		CompileResult ExpansionTable::registerCompile(const CompileRequest& _request)
		{
			return registerCompileWithLimits(_request, platformLimits(_request.platform), false);
		}

		CompileResult ExpansionTable::registerCompileWithLimits(
			const CompileRequest& _request
		,	const PlatformLimits& _limits
		,	bool _degraded
		)
		{
			CompileResult result = validateCompile(_request, _limits);
			const uint64_t key = makeKey(_request.shaderKey, _request.inputPrimitive);

			const bool canRegisterDegraded = _degraded
				&& Status::CompileLimitExceeded == result.status
				&& DegradationAction::ReduceExpansion == result.degradation.action
				&& result.degradation.safeMaxOutputPrimitives > 0
				&& result.degradation.safeMaxOutputPrimitives <= result.platformPrimitiveLimit;

			if (Status::Ok != result.status && !canRegisterDegraded)
			{
				++m_impl->rejectedCompiles;
				return result;
			}

			ExpansionRow row;
			row.shaderKey = _request.shaderKey;
			if (_request.shaderName != nullptr)
			{
				std::snprintf(row.shaderName, sizeof(row.shaderName), "%s", _request.shaderName);
			}
			row.platform = _request.platform;
			row.inputPrimitive = _request.inputPrimitive;
			row.outputPrimitive = _request.outputPrimitive;
			row.limits = _limits;
			row.maxOutput = Status::Ok == result.status
				? _request.maxOutputPrimitives
				: result.degradation.safeMaxOutputPrimitives;
			row.actualOutput = 0;
			row.lastGeometryInvocationCount = _request.geometryInvocationCount;
			row.compileChecks = 1;
			row.lastStatus = Status::Ok;
			row.degraded = canRegisterDegraded;

			const int32_t existing = findIndex(key);
			uint32_t rowIndex;
			if (existing >= 0)
			{
				rowIndex = uint32_t(existing);
				m_impl->rows[rowIndex] = row;
			}
			else
			{
				rowIndex = uint32_t(m_impl->rows.size());
				m_impl->rows.push_back(row);
				m_impl->index.emplace(key, rowIndex);
			}

			++m_impl->acceptedCompiles;
			if (canRegisterDegraded)
			{
				result.status = Status::Degraded;
				result.acceptedMaxOutput = row.maxOutput;
			}
			else
			{
				result.acceptedMaxOutput = row.maxOutput;
			}
			return result;
		}

		RuntimeResult ExpansionTable::validateRow(ExpansionRow& _row, const RuntimeSample& _sample) const
		{
			RuntimeResult result;
			result.maxOutput = _row.maxOutput;
			result.platformPrimitiveLimit = outputPrimitiveCapacity(
				_row.outputPrimitive
			,	_row.limits.maxOutputVertices
			);
			result.aggregateLimit = _row.limits.maxSubmitOutputPrimitives;

			if (uint32_t(_sample.inputPrimitive) != uint32_t(_row.inputPrimitive)
			||  0 == _sample.instanceCount
			||  0 == _sample.geometryInvocationCount)
			{
				result.status = Status::InvalidArgument;
				result.degradation.action = DegradationAction::FallbackToNonGeometry;
				result.degradation.reason = "Runtime sample does not match the table row.";
				return result;
			}

			bool overflow = false;
			const uint64_t perInvocation = checkedMultiply(
				_sample.actualOutputPerInvocation
			,	_sample.geometryInvocationCount
			,	&overflow
			);
			const uint64_t perInstance = checkedMultiply(perInvocation, _sample.inputPrimitiveCount, &overflow);
			const uint64_t total = checkedMultiply(perInstance, _sample.instanceCount, &overflow);
			result.totalOutputPrimitives = total;

			_row.actualOutput = _sample.actualOutputPerInvocation;
			_row.lastInputPrimitiveCount = _sample.inputPrimitiveCount;
			_row.lastInstanceCount = _sample.instanceCount;
			_row.lastGeometryInvocationCount = _sample.geometryInvocationCount;
			_row.lastTotalOutput = total;
			++_row.runtimeChecks;

			if (overflow)
			{
				result.status = Status::Overflow;
				_row.lastStatus = Status::Overflow;
				++_row.rejectedChecks;
				result.degradation = makeRuntimeDegradationPlan(_row, _sample, total);
				return result;
			}

			Status status = Status::Ok;
			if (_sample.actualOutputPerInvocation > _row.maxOutput)
			{
				status = Status::RuntimeLimitExceeded;
			}
			else if (_sample.actualOutputPerInvocation > result.platformPrimitiveLimit)
			{
				status = Status::CompileLimitExceeded;
			}
			else if (total > result.aggregateLimit)
			{
				status = Status::RuntimeLimitExceeded;
			}

			if (Status::Ok != status)
			{
				result.status = status;
				_row.lastStatus = status;
				++_row.rejectedChecks;
				result.degradation = makeRuntimeDegradationPlan(_row, _sample, total);
				return result;
			}

			result.status = Status::Ok;
			_row.lastStatus = Status::Ok;
			return result;
		}

		RuntimeResult ExpansionTable::validateRuntime(const RuntimeSample& _sample)
		{
			const uint64_t key = makeKey(_sample.shaderKey, _sample.inputPrimitive);
			const int32_t index = findIndex(key);
			if (index < 0)
			{
				return RuntimeResult{};
			}

			RuntimeResult result = validateRow(m_impl->rows[uint32_t(index)], _sample);
			if (Status::Ok == result.status)
			{
				++m_impl->acceptedRuntime;
			}
			else
			{
				++m_impl->rejectedRuntime;
			}
			return result;
		}

		ValidationReport ExpansionTable::validateTable() const
		{
			return validateTableInternal(true);
		}

		ValidationReport ExpansionTable::validateTableInternal(bool _measure) const
		{
			ValidationReport report;
			report.shaderCount = uint32_t(m_impl->rows.size());

			const auto start = std::chrono::steady_clock::now();
			for (uint32_t ii = 0; ii < report.shaderCount; ++ii)
			{
				const ExpansionRow& row = m_impl->rows[ii];
				bool valid = true;

				if (uint32_t(row.platform) >= uint32_t(RendererType::Count)
				||  uint32_t(row.inputPrimitive) >= uint32_t(Topology::Count)
				||  uint32_t(row.outputPrimitive) >= uint32_t(OutputTopology::Count)
				||  !row.limits.supported)
				{
					valid = false;
					if (Status::Ok == report.firstError)
					{
						report.firstError = Status::InvalidArgument;
						report.firstRowIndex = ii;
						std::snprintf(report.message, sizeof(report.message), "Row %u has an invalid platform/topology.", ii);
					}
				}

				const uint32_t platformCap = outputPrimitiveCapacity(
					row.outputPrimitive
				,	row.limits.maxOutputVertices
				);
				if (row.maxOutput > platformCap)
				{
					valid = false;
					if (Status::Ok == report.firstError)
					{
						report.firstError = Status::CompileLimitExceeded;
						report.firstRowIndex = ii;
						std::snprintf(report.message, sizeof(report.message)
							, "Row %u maxOutput %u exceeds platform cap %u."
							, ii, row.maxOutput, platformCap);
					}
				}

				if (row.actualOutput > row.maxOutput)
				{
					report.runtimeViolationCount++;
					valid = false;
					if (Status::Ok == report.firstError)
					{
						report.firstError = Status::RuntimeLimitExceeded;
						report.firstRowIndex = ii;
						std::snprintf(report.message, sizeof(report.message)
							, "Row %u actualOutput %u exceeds maxOutput %u."
							, ii, row.actualOutput, row.maxOutput);
					}
				}

				if (row.lastTotalOutput > row.limits.maxSubmitOutputPrimitives)
				{
					report.runtimeViolationCount++;
					valid = false;
					if (Status::Ok == report.firstError)
					{
						report.firstError = Status::RuntimeLimitExceeded;
						report.firstRowIndex = ii;
						std::snprintf(report.message, sizeof(report.message)
							, "Row %u amplified output %llu exceeds aggregate %u."
							, ii
							, static_cast<unsigned long long>(row.lastTotalOutput)
							, row.limits.maxSubmitOutputPrimitives);
					}
				}

				if (Status::Ok != row.lastStatus)
				{
					report.runtimeViolationCount++;
					valid = false;
				}

				if (valid)
				{
					++report.validCount;
				}
				else
				{
					++report.invalidCount;
				}
			}
			const auto end = std::chrono::steady_clock::now();
			if (_measure)
			{
				report.elapsedNanoseconds = uint64_t(
					std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count()
				);
			}
			return report;
		}

		const ExpansionRow* ExpansionTable::find(uint32_t _shaderKey, Topology::Enum _inputPrimitive) const
		{
			const int32_t index = findIndex(makeKey(_shaderKey, _inputPrimitive));
			return index < 0 ? nullptr : &m_impl->rows[uint32_t(index)];
		}

		bool ExpansionTable::remove(uint32_t _shaderKey, Topology::Enum _inputPrimitive)
		{
			const uint64_t key = makeKey(_shaderKey, _inputPrimitive);
			const int32_t index = findIndex(key);
			if (index < 0)
			{
				return false;
			}

			m_impl->index.erase(key);
			m_impl->rows[uint32_t(index)] = m_impl->rows.back();
			if (uint32_t(index) + 1u < m_impl->rows.size())
			{
				m_impl->index[makeKey(m_impl->rows[uint32_t(index)].shaderKey
					,	m_impl->rows[uint32_t(index)].inputPrimitive)] = uint32_t(index);
			}
			m_impl->rows.pop_back();
			return true;
		}

		uint32_t ExpansionTable::removeShader(uint32_t _shaderKey)
		{
			std::vector<uint64_t> keys;
			keys.reserve(m_impl->index.size());
			for (const auto& entry : m_impl->index)
			{
				if (uint32_t(entry.first >> 32) == _shaderKey)
				{
					keys.push_back(entry.first);
				}
			}

			uint32_t removed = 0;
			for (const uint64_t key : keys)
			{
				const Topology::Enum input = Topology::Enum(uint32_t(key & UINT64_C(0xffffffff)));
				if (remove(_shaderKey, input) )
				{
					++removed;
				}
			}
			return removed;
		}

		void ExpansionTable::clear()
		{
			m_impl->rows.clear();
			m_impl->index.clear();
			m_impl->acceptedCompiles = 0;
			m_impl->rejectedCompiles = 0;
			m_impl->acceptedRuntime = 0;
			m_impl->rejectedRuntime = 0;
		}

		uint32_t ExpansionTable::size() const
		{
			return uint32_t(m_impl->rows.size());
		}

		const ExpansionRow& ExpansionTable::operator[](uint32_t _index) const
		{
			return m_impl->rows[_index];
		}

		const ExpansionRow* ExpansionTable::rows() const
		{
			return m_impl->rows.empty() ? nullptr : m_impl->rows.data();
		}

		uint64_t ExpansionTable::acceptedCompiles() const { return m_impl->acceptedCompiles; }
		uint64_t ExpansionTable::rejectedCompiles() const { return m_impl->rejectedCompiles; }
		uint64_t ExpansionTable::acceptedRuntime() const { return m_impl->acceptedRuntime; }
		uint64_t ExpansionTable::rejectedRuntime() const { return m_impl->rejectedRuntime; }

		ExpansionTable& expansionTable()
		{
			static ExpansionTable s_table;
			return s_table;
		}

		namespace
		{
			bool parseUint(const char* _value, uint32_t* _out)
			{
				if (_value == nullptr || *_value == '\0')
				{
					return false;
				}
				char* end = nullptr;
				const unsigned long long value = std::strtoull(_value, &end, 10);
				if (end == _value || value > UINT32_MAX)
				{
					return false;
				}
				*_out = uint32_t(value);
				return true;
			}

			bool containsToken(const std::string& _haystack, const char* _token)
			{
				return _haystack.find(_token) != std::string::npos;
			}
		}

		bool parseManifest(const char* _source, size_t _sourceSize, CompileRequest* _request, char* _error, size_t _errorSize)
		{
			if (_error != nullptr && _errorSize > 0)
			{
				_error[0] = '\0';
			}
			if (_source == nullptr || _request == nullptr || _sourceSize == 0)
			{
				if (_error != nullptr && _errorSize > 0)
				{
					std::snprintf(_error, _errorSize, "Missing source or request.");
				}
				return false;
			}

			const std::string source(_source, _sourceSize);
			const size_t marker = source.find("BGFX_GEOMETRY_EXPANSION");
			if (marker == std::string::npos)
			{
				if (_error != nullptr && _errorSize > 0)
				{
					std::snprintf(_error, _errorSize, "BGFX_GEOMETRY_EXPANSION marker not found.");
				}
				return false;
			}

			const size_t lineEnd = source.find_first_of("\r\n", marker);
			const std::string line = source.substr(marker, lineEnd == std::string::npos ? std::string::npos : lineEnd - marker);

			auto assignU32 = [&](const char* _key, uint32_t* _out) -> bool
			{
				const std::string token = std::string(_key) + "=";
				const size_t pos = line.find(token);
				if (pos == std::string::npos)
				{
					return true;
				}
				size_t valueStart = pos + token.size();
				size_t valueEnd = line.find_first_of(" \t;", valueStart);
				const std::string value = line.substr(valueStart, valueEnd == std::string::npos ? std::string::npos : valueEnd - valueStart);
				return parseUint(value.c_str(), _out);
			};

			if (!assignU32("key", &_request->shaderKey)
			&&  !assignU32("shader", &_request->shaderKey))
			{
				if (_error != nullptr && _errorSize > 0) std::snprintf(_error, _errorSize, "Invalid shader key.");
				return false;
			}
			assignU32("max_vertices", &_request->declaredMaxOutputVertices);
			assignU32("maxvertexcount", &_request->declaredMaxOutputVertices);
			assignU32("max_output", &_request->maxOutputPrimitives);
			assignU32("max_output_primitives", &_request->maxOutputPrimitives);
			assignU32("components", &_request->outputComponentsPerVertex);
			assignU32("invocations", &_request->geometryInvocationCount);

			if (containsToken(line, "input=points") || containsToken(line, "input=point"))
			{
				_request->inputPrimitive = Topology::PointList;
			}
			else if (containsToken(line, "input=lines") || containsToken(line, "input=line_list"))
			{
				_request->inputPrimitive = Topology::LineList;
			}
			else if (containsToken(line, "input=line_strip"))
			{
				_request->inputPrimitive = Topology::LineStrip;
			}
			else if (containsToken(line, "input=tristrip") || containsToken(line, "input=triangle_strip"))
			{
				_request->inputPrimitive = Topology::TriStrip;
			}
			else if (containsToken(line, "input=triangles") || containsToken(line, "input=tri") || containsToken(line, "input=triangle_list"))
			{
				_request->inputPrimitive = Topology::TriList;
			}

			if (containsToken(line, "output=points") || containsToken(line, "output=point"))
			{
				_request->outputPrimitive = OutputTopology::PointList;
			}
			else if (containsToken(line, "output=line_strip"))
			{
				_request->outputPrimitive = OutputTopology::LineStrip;
			}
			else if (containsToken(line, "output=line_list") || containsToken(line, "output=lines"))
			{
				_request->outputPrimitive = OutputTopology::LineList;
			}
			else if (containsToken(line, "output=triangle_strip") || containsToken(line, "output=tristrip"))
			{
				_request->outputPrimitive = OutputTopology::TriangleStrip;
			}
			else if (containsToken(line, "output=triangle_list") || containsToken(line, "output=triangles") || containsToken(line, "output=tri"))
			{
				_request->outputPrimitive = OutputTopology::TriangleList;
			}

			if (containsToken(line, "platform=d3d11") || containsToken(line, "platform=direct3d11"))
			{
				_request->platform = RendererType::Direct3D11;
			}
			else if (containsToken(line, "platform=d3d12") || containsToken(line, "platform=direct3d12"))
			{
				_request->platform = RendererType::Direct3D12;
			}
			else if (containsToken(line, "platform=vulkan") || containsToken(line, "platform=vk"))
			{
				_request->platform = RendererType::Vulkan;
			}
			else if (containsToken(line, "platform=opengl") || containsToken(line, "platform=gl"))
			{
				_request->platform = RendererType::OpenGL;
			}
			else if (containsToken(line, "platform=gles") || containsToken(line, "platform=opengles"))
			{
				_request->platform = RendererType::OpenGLES;
			}
			else if (containsToken(line, "platform=metal"))
			{
				_request->platform = RendererType::Metal;
			}
			else if (containsToken(line, "platform=webgpu") || containsToken(line, "platform=wgpu"))
			{
				_request->platform = RendererType::WebGPU;
			}
			else if (containsToken(line, "platform=noop"))
			{
				_request->platform = RendererType::Noop;
			}

			return true;
		}

	} // namespace geometry
} // namespace bgfx
