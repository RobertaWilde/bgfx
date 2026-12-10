#include <bgfx/vertex_buffer_alignment.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

using namespace bgfx;

namespace
{
	static const uint32_t kDescriptorCount = 64;
	static const uint32_t kIterations = 20000000;
	volatile uint32_t g_sink;

#if defined(__GNUC__) || defined(__clang__)
	__attribute__((noinline))
#elif defined(_MSC_VER)
	__declspec(noinline)
#endif
	uint32_t referenceStatus(const VertexBufferStream& _stream, const VertexBufferAlignmentPolicy& _policy)
	{
		// Equivalent reference implementation used by the overhead gate.
		const uint32_t alignment = 0 != _stream.alignment ? _stream.alignment : _policy.defaultAlignment;
		if (0 == alignment || 0 != (alignment & (alignment - 1) ) )
		{
			return uint32_t(VertexBufferValidationStatus::InvalidAlignment);
		}

		if (0 == _stream.stride || _stream.stride > _policy.maxStride)
		{
			return uint32_t(VertexBufferValidationStatus::InvalidStride);
		}

		const uint64_t first = uint64_t(_stream.offset) + uint64_t(_stream.startVertex) * _stream.stride;
		if (first > _stream.bufferSize)
		{
			return uint32_t(VertexBufferValidationStatus::OutOfBounds);
		}

		const uint64_t available = uint64_t(_stream.bufferSize) - first;
		uint32_t count = _stream.numVertices;
		if (UINT32_MAX == count && _policy.allowRemainingCount)
		{
			count = uint32_t(available / _stream.stride);
		}

		const uint64_t bytes = uint64_t(count) * _stream.stride;
		if (bytes > available)
		{
			return uint32_t(VertexBufferValidationStatus::OutOfBounds);
		}

		if (0 != (_stream.offset & (alignment - 1) ) || 0 != (first & (alignment - 1) ) )
		{
			return uint32_t(VertexBufferValidationStatus::MisalignedOffset);
		}

		if (0 != _stream.attributeSize)
		{
			if (_stream.attributeSize > _stream.stride)
			{
				return uint32_t(VertexBufferValidationStatus::AttributeExceedsStride);
			}

			if (_stream.offset % _stream.stride > _stream.stride - _stream.attributeSize)
			{
				return uint32_t(VertexBufferValidationStatus::AttributeCrossesVertex);
			}
		}

		return uint32_t(VertexBufferValidationStatus::Ok);
	}

	template <typename Fn>
	double measure(Fn _fn, const std::vector<VertexBufferStream>& _streams, const VertexBufferAlignmentPolicy& _policy)
	{
		for (uint32_t ii = 0; ii < 100000; ++ii)
		{
			g_sink += _fn(_streams[ii % kDescriptorCount], _policy);
		}

		const auto begin = std::chrono::steady_clock::now();
		for (uint32_t ii = 0; ii < kIterations; ++ii)
		{
			g_sink += _fn(_streams[ii % kDescriptorCount], _policy);
		}
		const auto end = std::chrono::steady_clock::now();

		return std::chrono::duration<double, std::nano>(end - begin).count() / double(kIterations);
	}

	double median(std::vector<double> _values)
	{
		std::sort(_values.begin(), _values.end());
		return _values[_values.size() / 2];
	}
}

int main()
{
	std::vector<VertexBufferStream> streams;
	streams.reserve(kDescriptorCount);
	for (uint32_t ii = 0; ii < kDescriptorCount; ++ii)
	{
		VertexBufferStream stream;
		stream.bufferSize    = 4096 + ii * 64;
		stream.offset        = (ii % 4) * 8;
		stream.stride        = 12u + (ii % 8) * 4;
		stream.startVertex   = 0;
		stream.numVertices   = 8 + ii;
		stream.alignment     = 4;
		stream.attributeSize = 0;
		stream.stream        = uint16_t(ii % 8 + 1);
		streams.push_back(stream);
	}

	const VertexBufferAlignmentPolicy policy;
	std::vector<double> referenceSamples;
	std::vector<double> validatorSamples;
	for (uint32_t sample = 0; sample < 9; ++sample)
	{
		referenceSamples.push_back(measure(referenceStatus, streams, policy));
		validatorSamples.push_back(measure(
			[](const VertexBufferStream& _stream, const VertexBufferAlignmentPolicy& _policy)
			{
				return uint32_t(validateVertexBufferStatus(_stream, _policy));
			},
			streams,
			policy));
	}

	const double referenceNs = median(referenceSamples);
	const double validatorNs = median(validatorSamples);
	const double ratio = validatorNs / referenceNs;

	std::printf("reference: %.3f ns/call\n", referenceNs);
	std::printf("validator: %.3f ns/call\n", validatorNs);
	std::printf("overhead ratio: %.4f (limit 1.0500)\n", ratio);
	std::printf("sink: %u\n", uint32_t(g_sink));

	if (ratio > 1.05)
	{
		std::printf("benchmark_vertex_buffer_alignment: FAIL\n");
		return 1;
	}

	std::printf("benchmark_vertex_buffer_alignment: PASS\n");
	return 0;
}
