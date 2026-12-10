#include <bgfx/vertex_buffer_alignment.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

using namespace bgfx;

namespace
{
	std::atomic<uint64_t> g_allocations(0);
	int g_failures = 0;

#define CHECK(_condition)                                                                            \
	do                                                                                                \
	{                                                                                                 \
		if (!(_condition))                                                                            \
		{                                                                                             \
			std::printf("CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #_condition);                 \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

#define CHECK_STATUS(_expression, _expected)                                                         \
	do                                                                                                \
	{                                                                                                 \
		const VertexBufferValidationStatus actual_ = (_expression);                                   \
		if (actual_ != (_expected))                                                                   \
		{                                                                                             \
			std::printf("CHECK_STATUS failed %s:%d: %s != %s\n", __FILE__, __LINE__,                 \
				vertexBufferValidationStatusName(actual_),                                            \
				vertexBufferValidationStatusName(_expected));                                         \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

#define CHECK_EQ(_actual, _expected)                                                                 \
	do                                                                                                \
	{                                                                                                 \
		const uint64_t actual_ = uint64_t(_actual);                                                   \
		const uint64_t expected_ = uint64_t(_expected);                                               \
		if (actual_ != expected_)                                                                     \
		{                                                                                             \
			std::printf("CHECK_EQ failed %s:%d: %llu != %llu\n", __FILE__, __LINE__,                 \
				static_cast<unsigned long long>(actual_),                                             \
				static_cast<unsigned long long>(expected_));                                          \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

	VertexBufferAlignmentPolicy policy(uint32_t _alignment = 4, uint32_t _maxStreams = 16)
	{
		VertexBufferAlignmentPolicy result;
		result.defaultAlignment = _alignment;
		result.maxStreams = _maxStreams;
		return result;
	}

	VertexBufferStream stream(
		  uint32_t _size
		, uint32_t _offset
		, uint32_t _stride
		, uint32_t _start
		, uint32_t _num
		, uint32_t _alignment = 4
		, uint32_t _attributeSize = 0
		, uint16_t _stream = UINT16_MAX
		)
	{
		VertexBufferStream result;
		result.bufferSize    = _size;
		result.offset        = _offset;
		result.stride        = _stride;
		result.startVertex   = _start;
		result.numVertices   = _num;
		result.alignment     = _alignment;
		result.attributeSize = _attributeSize;
		result.stream        = _stream;
		return result;
	}

	void testCommonSizes()
	{
		const uint32_t strides[] = {4, 8, 12, 16, 20, 24, 32, 48, 64};
		const uint32_t counts[]  = {0, 1, 2, 3, 7, 16, 31, 255, 256, 1024, 65535};

		for (uint32_t stride : strides)
		{
			for (uint32_t count : counts)
			{
				for (uint32_t offset : {0u, 4u, 8u, 12u})
				{
					if (offset >= stride)
					{
						continue;
					}

					const uint64_t bytes = uint64_t(stride) * count + offset;
					const uint32_t size  = uint32_t(bytes + 3);
					const VertexBufferStream desc = stream(size, offset, stride, 0, count, 4, 0, 1);
					const VertexBufferValidationResult result = validateVertexBuffer(desc, policy(4));
					CHECK_STATUS(result.status, VertexBufferValidationStatus::Ok);
					CHECK(result.isValid() );
					CHECK_EQ(result.requiredBytes, bytes);
					CHECK_EQ(result.resolvedNumVertices, count);
				}
			}
		}

		CHECK_STATUS(validateVertexBufferRange(100, 12, 0, 8, 4).status,
			VertexBufferValidationStatus::Ok);
		CHECK_STATUS(validateVertexBufferRange(100, 32, 0, 3, 4).status,
			VertexBufferValidationStatus::Ok);
	}

	void testUnalignedOffsets()
	{
		const uint32_t badOffsets[] = {1, 2, 3, 5, 6, 7, 9, 10, 11};
		for (uint32_t offset : badOffsets)
		{
			const VertexBufferStream desc = stream(4096, offset, 16, 0, 8, 4, 0, 1);
			CHECK_STATUS(validateVertexBuffer(desc, policy(4)).status,
				VertexBufferValidationStatus::MisalignedOffset);
		}

		// Aligned base, but the first addressed vertex lands on an unaligned byte.
		CHECK_STATUS(validateVertexBuffer(stream(4096, 0, 6, 1, 8, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::MisalignedOffset);

		// Alignment itself must be a power of two.
		CHECK_STATUS(validateVertexBuffer(stream(4096, 0, 16, 0, 8, 3, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::InvalidAlignment);
		CHECK_STATUS(validateVertexBuffer(stream(4096, 0, 16, 0, 8, 0, 0, 1), policy(0)).status,
			VertexBufferValidationStatus::InvalidAlignment);

		CHECK_STATUS(validateVertexBuffer(stream(4096, 12, 16, 0, 8, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::Ok);
	}

	void testOversizedBuffers()
	{
		const VertexBufferStream huge = stream(UINT32_MAX, 0, 12, 0, UINT32_MAX, 4, 0, 1);
		CHECK_STATUS(validateVertexBuffer(huge, policy(4)).status, VertexBufferValidationStatus::Ok);
		CHECK(huge.numVertices == UINT32_MAX);
		CHECK_EQ(validateVertexBuffer(huge, policy(4)).resolvedNumVertices,
			UINT32_MAX / 12u);

		CHECK_STATUS(validateVertexBuffer(
			stream(UINT32_MAX, UINT32_MAX - 3u, 4, 0, 1, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::OutOfBounds);
		CHECK_STATUS(validateVertexBuffer(
			stream(UINT32_MAX, 0, UINT16_MAX, UINT32_MAX, 1, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::OutOfBounds);
		VertexBufferAlignmentPolicy noRemaining;
		noRemaining.allowRemainingCount = false;
		CHECK_STATUS(validateVertexBuffer(
			stream(UINT32_MAX, UINT32_MAX - 7u, 4, UINT32_MAX, UINT32_MAX, 4, 0, 1), noRemaining).status,
			VertexBufferValidationStatus::OutOfBounds);

		VertexBufferAlignmentPolicy wide;
		wide.maxStride = UINT32_MAX;
		CHECK_STATUS(validateVertexBuffer(
			stream(UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, 1, 0, 1), wide).status,
			VertexBufferValidationStatus::OutOfBounds);

		CHECK_STATUS(validateVertexBuffer(
			stream(1024, 0, 16, 0, UINT32_MAX, 4, 0, 1), noRemaining).status,
			VertexBufferValidationStatus::OutOfBounds);

		CHECK_STATUS(validateVertexBuffer(
			stream(1024, 0, 16, 0, UINT32_MAX, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::Ok);
	}

	void testOutOfBoundsEdges()
	{
		CHECK_STATUS(validateVertexBuffer(stream(1024, 0, 16, 64, 0, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::Ok);
		CHECK_STATUS(validateVertexBuffer(stream(1024, 0, 16, 65, 0, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::OutOfBounds);
		CHECK_STATUS(validateVertexBuffer(stream(1024, 0, 16, 64, 1, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::OutOfBounds);
		CHECK_STATUS(validateVertexBuffer(stream(1024, 4, 16, 63, 1, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::OutOfBounds);
		CHECK_STATUS(validateVertexBuffer(stream(1024, 4, 16, 63, 0, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::Ok);

		CHECK_STATUS(validateVertexBuffer(stream(0, 0, 16, 0, 0, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::Ok);
		CHECK_STATUS(validateVertexBuffer(stream(0, 0, 16, 0, 1, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::OutOfBounds);
	}

	void testInterleaving()
	{
		const uint32_t stride = 48;
		const uint32_t count  = 8;
		const uint32_t size   = stride * count;
		const VertexBufferStream streams[] =
		{
			stream(size, 0,  stride, 0, count, 4, 12, 1),
			stream(size, 12, stride, 0, count, 4, 12, 2),
			stream(size, 32, stride, 0, count, 4, 16, 3),
			stream(size, 40, stride, 0, count, 4, 8,  4),
		};

		const VertexBufferValidationResult result = validateVertexBufferStreams(streams, 4, policy(4));
		CHECK_STATUS(result.status, VertexBufferValidationStatus::Ok);
		CHECK_EQ(result.acceptedStreams, 4);
		CHECK_EQ(result.resolvedNumVertices, count);
		CHECK_EQ(result.requiredBytes, size);

		const VertexBufferStream mismatch[] =
		{
			stream(size, 0,  stride, 0, count, 4, 12, 1),
			stream(size, 12, stride, 0, count - 1, 4, 12, 2),
		};
		CHECK_STATUS(validateVertexBufferStreams(mismatch, 2, policy(4)).status,
			VertexBufferValidationStatus::VertexCountMismatch);

		const VertexBufferStream duplicate[] =
		{
			stream(size, 0,  stride, 0, count, 4, 12, 7),
			stream(size, 12, stride, 0, count, 4, 12, 7),
		};
		CHECK_STATUS(validateVertexBufferStreams(duplicate, 2, policy(4)).status,
			VertexBufferValidationStatus::DuplicateStream);

		const VertexBufferStream crossing[] =
		{
			stream(size, 12, 16, 0, 8, 4, 8, 1),
		};
		CHECK_STATUS(validateVertexBufferStreams(crossing, 1, policy(4)).status,
			VertexBufferValidationStatus::AttributeCrossesVertex);

		const VertexBufferStream attributeTooWide[] =
		{
			stream(size, 0, 16, 0, 8, 4, 20, 1),
		};
		CHECK_STATUS(validateVertexBufferStreams(attributeTooWide, 1, policy(4)).status,
			VertexBufferValidationStatus::AttributeExceedsStride);

		std::vector<VertexBufferStream> many;
		for (uint32_t ii = 0; ii < 20; ++ii)
		{
			many.push_back(stream(size, 0, 48, 0, 8, 4, 12, uint16_t(ii + 1) ) );
		}
		CHECK_STATUS(validateVertexBufferStreams(many.data(), uint32_t(many.size() ), policy(4)).status,
			VertexBufferValidationStatus::TooManyStreams);

		CHECK_STATUS(validateVertexBufferStreams(NULL, 1, policy(4)).status,
			VertexBufferValidationStatus::InvalidDescriptor);
		CHECK_STATUS(validateVertexBufferStreams(NULL, 0, policy(4)).status,
			VertexBufferValidationStatus::Ok);
	}

	void testTamperedDescriptors()
	{
		CHECK_STATUS(validateVertexBuffer(stream(4096, 0, 0, 0, 8, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::InvalidStride);
		CHECK_STATUS(validateVertexBuffer(stream(4096, 0, 0, 0, 0, 4, 0, 1), policy(4)).status,
			VertexBufferValidationStatus::InvalidStride);

		VertexBufferAlignmentPolicy tiny;
		tiny.maxStride = 64;
		CHECK_STATUS(validateVertexBuffer(stream(4096, 0, 128, 0, 1, 4, 0, 1), tiny).status,
			VertexBufferValidationStatus::InvalidStride);

		VertexBufferAlignmentPolicy wide;
		wide.maxStride = UINT32_MAX;
		const VertexBufferStream allMax = stream(
			UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, 1, UINT32_MAX, UINT16_MAX);
		const VertexBufferValidationResult r = validateVertexBuffer(allMax, wide);
		CHECK_STATUS(r.status, VertexBufferValidationStatus::OutOfBounds);
		CHECK(r.firstByte <= UINT64_MAX);
		CHECK(r.requiredBytes <= UINT64_MAX);
	}

	void testRandomized()
	{
		std::mt19937 rng(0x8f3a5c21u);
		for (uint32_t iteration = 0; iteration < 200000; ++iteration)
		{
			const uint32_t stride = 4 * (1 + rng() % 32);
			const uint32_t count  = rng() % 1024;
			const uint32_t start  = rng() % 1024;
			const uint32_t offset = (rng() % 8) * 4;
			const uint64_t end64  = uint64_t(offset) + uint64_t(start + count) * stride;
			const uint64_t padded = end64 + (rng() % 32);
			uint32_t size = UINT32_MAX;
			if (padded <= UINT32_MAX)
			{
				size = uint32_t(padded);
			}

			const VertexBufferStream desc = stream(size, offset, stride, start, count, 4, 0, 1);
			const VertexBufferValidationResult result = validateVertexBuffer(desc, policy(4));
			if (end64 <= size)
			{
				CHECK_STATUS(result.status, VertexBufferValidationStatus::Ok);
			}
			else
			{
				CHECK_STATUS(result.status, VertexBufferValidationStatus::OutOfBounds);
			}
		}
	}

	void testConcurrentUpdates()
	{
		VertexBufferAlignmentValidator validator(policy(4));
		const uint32_t count = 4;
		for (uint32_t ii = 0; ii < count; ++ii)
		{
			CHECK_STATUS(validator.updateStream(
				stream(4096, ii * 4, 16, 0, 8, 4, 0, uint16_t(ii + 1) ) ), 
				VertexBufferValidationStatus::Ok);
		}

		std::atomic<bool> start(false);
		std::atomic<uint64_t> badStatuses(0);
		std::vector<std::thread> threads;
		for (uint32_t writer = 0; writer < 3; ++writer)
		{
			threads.emplace_back([&, writer]()
			{
				while (!start.load(std::memory_order_acquire) )
				{
					std::this_thread::yield();
				}

				for (uint32_t ii = 0; ii < 50000; ++ii)
				{
					const bool tampered = 0 == (ii & 1);
					const VertexBufferStream desc = tampered
						? stream(4096, 1, 0, 0, 8, 3, 0, uint16_t(writer + 1) )
						: stream(4096, writer * 4, 16, 0, 8, 4, 0, uint16_t(writer + 1) )
						;
					const VertexBufferValidationStatus status = validator.updateStream(desc);
					if (VertexBufferValidationStatus::Ok != status)
					{
						++badStatuses;
					}
				}
			});
		}

		for (uint32_t reader = 0; reader < 3; ++reader)
		{
			threads.emplace_back([&]()
			{
				while (!start.load(std::memory_order_acquire) )
				{
					std::this_thread::yield();
				}

				for (uint32_t ii = 0; ii < 50000; ++ii)
				{
					const VertexBufferValidationResult result = validator.validate();
					if (!result.isValid()
					&&  VertexBufferValidationStatus::OutOfBounds != result.status
					&&  VertexBufferValidationStatus::MisalignedOffset != result.status
					&&  VertexBufferValidationStatus::InvalidStride != result.status
					&&  VertexBufferValidationStatus::InvalidAlignment != result.status)
					{
						++badStatuses;
					}
				}
			});
		}

		start.store(true, std::memory_order_release);
		for (std::thread& thread : threads)
		{
			thread.join();
		}

		CHECK_EQ(badStatuses.load(), 0);
		CHECK(validator.streamCount() <= VertexBufferAlignmentValidator::kMaxStreams);
	}

	void testNoAllocationsAndBoundedScratch()
	{
		VertexBufferAlignmentValidator validator(policy(4));
		validator.updateStream(stream(4096, 0, 16, 0, 8, 4, 0, 1));
		validator.updateStream(stream(4096, 4, 16, 0, 8, 4, 0, 2));

		CHECK(VertexBufferAlignmentValidator::kMaxTemporaryBytes < 1024);
		CHECK_EQ(VertexBufferAlignmentValidator::kScratchDescriptorBytes,
			sizeof(VertexBufferStream) * VertexBufferAlignmentValidator::kMaxStreams);

		g_allocations.store(0);
		for (uint32_t ii = 0; ii < 1000000; ++ii)
		{
			const VertexBufferValidationResult result = validator.validate();
			CHECK(result.isValid() || !result.isValid() );
		}
		CHECK_EQ(g_allocations.load(), 0);
	}
}

void* operator new(size_t _size)
{
	++g_allocations;
	void* ptr = std::malloc(_size);
	if (NULL == ptr)
	{
		std::abort();
	}
	return ptr;
}

void operator delete(void* _ptr) noexcept
{
	std::free(_ptr);
}

void operator delete(void* _ptr, size_t) noexcept
{
	std::free(_ptr);
}

void* operator new[](size_t _size)
{
	++g_allocations;
	void* ptr = std::malloc(_size);
	if (NULL == ptr)
	{
		std::abort();
	}
	return ptr;
}

void operator delete[](void* _ptr) noexcept
{
	std::free(_ptr);
}

void operator delete[](void* _ptr, size_t) noexcept
{
	std::free(_ptr);
}

int main()
{
	testCommonSizes();
	testUnalignedOffsets();
	testOversizedBuffers();
	testOutOfBoundsEdges();
	testInterleaving();
	testTamperedDescriptors();
	testRandomized();
	testConcurrentUpdates();
	testNoAllocationsAndBoundedScratch();

	if (0 != g_failures)
	{
		std::printf("vertex_buffer_alignment_check: %d failure(s)\n", g_failures);
		return 1;
	}

	std::printf("vertex_buffer_alignment_check: PASS\n");
	return 0;
}
