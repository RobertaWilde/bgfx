#ifndef BGFX_VERTEX_BUFFER_ALIGNMENT_H_HEADER_GUARD
#define BGFX_VERTEX_BUFFER_ALIGNMENT_H_HEADER_GUARD

#include <stddef.h>
#include <stdint.h>

#include <mutex>

namespace bgfx
{
	constexpr uint32_t kVertexBufferValidationMaxStreams = 16;
	constexpr uint32_t kVertexBufferValidationInvalidStream = UINT32_MAX;
	constexpr uint32_t kVertexBufferValidationDefaultAlignment = 4;

	enum class VertexBufferValidationStatus : uint8_t
	{
		Ok = 0,
		InvalidDescriptor,
		InvalidStride,
		InvalidAlignment,
		MisalignedOffset,
		OutOfBounds,
		RangeOverflow,
		TooManyStreams,
		DuplicateStream,
		VertexCountMismatch,
		AttributeExceedsStride,
		AttributeCrossesVertex,
		StreamNotFound,
		Busy,

		Count,
	};

	const char* vertexBufferValidationStatusName(VertexBufferValidationStatus _status);

	/// Alignment and range policy applied to every stream.
	///
	/// `defaultAlignment` is the required byte alignment of the stream base and
	/// of the first addressed vertex. `maxStride` is also the hard upper bound
	/// used before any range arithmetic is performed.
	struct VertexBufferAlignmentPolicy
	{
		uint32_t defaultAlignment = kVertexBufferValidationDefaultAlignment;
		uint32_t maxStride = UINT16_MAX;
		uint32_t maxStreams = kVertexBufferValidationMaxStreams;
		/// bgfx uses `UINT32_MAX` for "to the end of the buffer".
		bool allowRemainingCount = true;
		bool requireEqualVertexCounts = true;
		bool requireUniqueStreams = true;
	};

	/// A single vertex stream view.
	///
	/// `bufferSize` is the size of the whole GPU buffer. `offset` is the byte
	/// offset at which this stream starts inside that buffer. The addressed
	/// range is:
	///
	///   [offset + startVertex*stride, offset + (startVertex+numVertices)*stride)
	///
	/// `attributeSize` is optional. When non-zero it describes the bytes read
	/// for this attribute per vertex and is used to verify that an interleaved
	/// attribute does not cross into the next vertex.
	///
	/// The descriptor contains no data pointer. Validation therefore cannot and
	/// does not copy or read the vertex buffer contents.
	struct VertexBufferStream
	{
		uint32_t bufferSize = 0;
		uint32_t offset = 0;
		uint32_t stride = 0;
		uint32_t startVertex = 0;
		uint32_t numVertices = 0;
		/// Zero selects `VertexBufferAlignmentPolicy::defaultAlignment`.
		uint32_t alignment = 0;
		/// Optional attribute width for interleaved streams.
		uint32_t attributeSize = 0;
		/// Stream identifier. `UINT16_MAX` means "unspecified"; the array
		/// position is then used for duplicate detection and diagnostics.
		uint16_t stream = UINT16_MAX;
	};

	struct VertexBufferValidationResult
	{
		VertexBufferValidationStatus status = VertexBufferValidationStatus::Ok;
		uint32_t failingStream = kVertexBufferValidationInvalidStream;
		uint32_t streamIndex = kVertexBufferValidationInvalidStream;
		uint32_t checkedStreams = 0;
		uint32_t acceptedStreams = 0;
		uint32_t resolvedNumVertices = 0;
		uint32_t alignment = 0;
		uint16_t streamId = UINT16_MAX;
		uint64_t firstByte = 0;
		uint64_t requiredBytes = 0;
		uint64_t availableBytes = 0;
		uint64_t generation = 0;
		bool clamped = false;
		bool valid = false;

		bool isValid() const { return valid && VertexBufferValidationStatus::Ok == status; }
		bool IsValid() const { return isValid(); }
		bool accepted() const { return isValid(); }
		bool Accepted() const { return isValid(); }
		const char* error() const { return vertexBufferValidationStatusName(status); }
		const char* GetError() const { return error(); }
		explicit operator bool() const { return isValid(); }
	};

	namespace detail
	{
		inline uint32_t resolveStreamId(const VertexBufferStream& _stream, uint32_t _index)
		{
			return UINT16_MAX == _stream.stream
				? _index
				: uint32_t(_stream.stream)
				;
		}

		inline VertexBufferValidationResult validateSingle(
			  const VertexBufferStream& _stream
			, const VertexBufferAlignmentPolicy& _policy
			)
		{
			VertexBufferValidationResult result;
			result.checkedStreams = 1;
			result.streamId = uint16_t(resolveStreamId(_stream, 0) );
			result.failingStream = 0;
			result.streamIndex = 0;

			const uint32_t alignment = 0 != _stream.alignment
				? _stream.alignment
				: _policy.defaultAlignment
				;
			result.alignment = alignment;

			if (0 == alignment
			||  0 != (alignment & (alignment-1) ) )
			{
				result.status = VertexBufferValidationStatus::InvalidAlignment;
				return result;
			}

			if (0 == _stream.stride
			||  _stream.stride > _policy.maxStride)
			{
				result.status = VertexBufferValidationStatus::InvalidStride;
				return result;
			}

			const uint64_t startOffset = uint64_t(_stream.startVertex) * _stream.stride;
			if (startOffset > UINT64_MAX - _stream.offset)
			{
				result.status = VertexBufferValidationStatus::RangeOverflow;
				return result;
			}

			const uint64_t firstByte = uint64_t(_stream.offset) + startOffset;
			result.firstByte = firstByte;
			if (firstByte > _stream.bufferSize)
			{
				result.status = VertexBufferValidationStatus::OutOfBounds;
				return result;
			}

			const uint64_t available = uint64_t(_stream.bufferSize) - firstByte;
			result.availableBytes = available;

			uint32_t numVertices = _stream.numVertices;
			if (UINT32_MAX == numVertices
			&&  _policy.allowRemainingCount)
			{
				numVertices = uint32_t(available / _stream.stride);
				result.clamped = true;
			}
			result.resolvedNumVertices = numVertices;

			if (0 != _stream.attributeSize)
			{
				if (_stream.attributeSize > _stream.stride)
				{
					result.status = VertexBufferValidationStatus::AttributeExceedsStride;
					return result;
				}

				const uint32_t attributeOffset = _stream.offset % _stream.stride;
				if (attributeOffset > _stream.stride - _stream.attributeSize)
				{
					result.status = VertexBufferValidationStatus::AttributeCrossesVertex;
					return result;
				}
			}

			const uint64_t rangeBytes = 0 == numVertices
				? 0
				: (0 != _stream.attributeSize
					? uint64_t(numVertices - 1) * _stream.stride + _stream.attributeSize
					: uint64_t(numVertices) * _stream.stride
					)
				;
			if (rangeBytes > available)
			{
				result.requiredBytes = firstByte + rangeBytes;
				result.status = VertexBufferValidationStatus::OutOfBounds;
				return result;
			}
			result.requiredBytes = firstByte + rangeBytes;

			if (0 != (_stream.offset & (alignment-1) )
			||  0 != (firstByte & (alignment-1) ) )
			{
				result.status = VertexBufferValidationStatus::MisalignedOffset;
				return result;
			}

			result.acceptedStreams = 1;
			result.valid = true;
			return result;
		}
	} // namespace detail

	/// Validate one stream using the supplied policy.
	inline VertexBufferValidationResult validateVertexBuffer(
		  const VertexBufferStream& _stream
		, const VertexBufferAlignmentPolicy& _policy = VertexBufferAlignmentPolicy()
		)
	{
		return detail::validateSingle(_stream, _policy);
	}

	inline VertexBufferValidationResult validateVertexStream(
		  const VertexBufferStream& _stream
		, const VertexBufferAlignmentPolicy& _policy = VertexBufferAlignmentPolicy()
		)
	{
		return detail::validateSingle(_stream, _policy);
	}

	/// Validate a batch of streams. Streams may point into the same interleaved
	/// buffer; overlapping byte ranges are expected and allowed. If
	/// `attributeSize` is provided, each attribute must stay inside its vertex.
	inline VertexBufferValidationResult validateVertexBufferStreams(
		  const VertexBufferStream* _streams
		, uint32_t _count
		, const VertexBufferAlignmentPolicy& _policy = VertexBufferAlignmentPolicy()
		)
	{
		VertexBufferValidationResult result;

		if (0 != _count
		&&  NULL == _streams)
		{
			result.status = VertexBufferValidationStatus::InvalidDescriptor;
			return result;
		}

		const uint32_t maxStreams = _policy.maxStreams < kVertexBufferValidationMaxStreams
			? _policy.maxStreams
			: kVertexBufferValidationMaxStreams
			;
		if (_count > maxStreams)
		{
			result.status = VertexBufferValidationStatus::TooManyStreams;
			return result;
		}

		if (0 == _count)
		{
			result.valid = true;
			return result;
		}

		uint32_t expectedVertices = 0;
		uint64_t requiredBytes = 0;
		for (uint32_t ii = 0; ii < _count; ++ii)
		{
			const VertexBufferStream& stream = _streams[ii];
			const VertexBufferValidationResult single = detail::validateSingle(stream, _policy);
			++result.checkedStreams;

			if (!single.isValid() )
			{
				result.status      = single.status;
				result.streamId    = single.streamId;
				result.failingStream = ii;
				result.streamIndex = ii;
				result.firstByte   = single.firstByte;
				result.requiredBytes = single.requiredBytes;
				result.availableBytes = single.availableBytes;
				result.resolvedNumVertices = single.resolvedNumVertices;
				result.alignment   = single.alignment;
				result.clamped     = single.clamped;
				return result;
			}

			const uint32_t streamId = detail::resolveStreamId(stream, ii);
			if (_policy.requireUniqueStreams)
			{
				for (uint32_t jj = 0; jj < ii; ++jj)
				{
					if (streamId == detail::resolveStreamId(_streams[jj], jj) )
					{
						result.status   = VertexBufferValidationStatus::DuplicateStream;
						result.streamId = uint16_t(streamId);
						result.failingStream = ii;
						result.streamIndex = ii;
						return result;
					}
				}
			}

			if (0 == ii)
			{
				expectedVertices = single.resolvedNumVertices;
				result.resolvedNumVertices = expectedVertices;
			}
			else if (_policy.requireEqualVertexCounts
				 &&  expectedVertices != single.resolvedNumVertices)
			{
				result.status   = VertexBufferValidationStatus::VertexCountMismatch;
				result.streamId = uint16_t(streamId);
				result.failingStream = ii;
				result.streamIndex = ii;
				return result;
			}

			if (single.requiredBytes > requiredBytes)
			{
				requiredBytes = single.requiredBytes;
			}

			++result.acceptedStreams;
		}

		result.requiredBytes = requiredBytes;
		result.valid = true;
		return result;
	}

	inline VertexBufferValidationResult validateVertexBufferAlignment(
		  const VertexBufferStream* _streams
		, uint32_t _count
		, const VertexBufferAlignmentPolicy& _policy = VertexBufferAlignmentPolicy()
		)
	{
		return validateVertexBufferStreams(_streams, _count, _policy);
	}

	/// Convenience entry point for the common single-buffer case.
	inline VertexBufferValidationResult validateVertexBufferRange(
		  uint32_t _bufferSize
		, uint32_t _stride
		, uint32_t _startVertex
		, uint32_t _numVertices
		, uint32_t _alignment = 0
		, uint32_t _offset = 0
		)
	{
		VertexBufferStream stream;
		stream.bufferSize  = _bufferSize;
		stream.offset      = _offset;
		stream.stride      = _stride;
		stream.startVertex = _startVertex;
		stream.numVertices = _numVertices;
		stream.alignment   = _alignment;
		return detail::validateSingle(stream, VertexBufferAlignmentPolicy() );
	}

	/// Minimal status-only check. It uses the same overflow-safe arithmetic as
	/// `validateVertexBuffer` and is the preferred entry point when diagnostics
	/// are not needed on the hot path.
	inline VertexBufferValidationStatus validateVertexBufferStatus(
		  const VertexBufferStream& _stream
		, const VertexBufferAlignmentPolicy& _policy = VertexBufferAlignmentPolicy()
		)
	{
		return detail::validateSingle(_stream, _policy).status;
	}

	/// Stateful, bounded validator for descriptors that are updated concurrently.
	///
	/// All shared state is protected by an internal mutex. `validate()` copies
	/// only the fixed-size descriptor array (never vertex contents), releases
	/// the lock, and runs the stateless validation on the private snapshot.
	/// The component never allocates after construction and never grows beyond
	/// `kVertexBufferValidationMaxStreams` descriptors.
	class VertexBufferAlignmentValidator
	{
	public:
		static constexpr uint32_t kMaxStreams = kVertexBufferValidationMaxStreams;
		static constexpr size_t kScratchDescriptorBytes =
			sizeof(VertexBufferStream) * kVertexBufferValidationMaxStreams;
		static constexpr size_t kMaxTemporaryBytes =
			kScratchDescriptorBytes + 192;

		VertexBufferAlignmentValidator();
		explicit VertexBufferAlignmentValidator(const VertexBufferAlignmentPolicy& _policy);

		VertexBufferAlignmentValidator(const VertexBufferAlignmentValidator&) = delete;
		VertexBufferAlignmentValidator& operator=(const VertexBufferAlignmentValidator&) = delete;

		/// Replace or append a stream. The raw descriptor is stored; any
		/// malformed values are reported by `validate()` instead of silently
		/// dropped. The stream identifier selects an existing row. An
		/// unspecified identifier appends a row.
		VertexBufferValidationStatus updateStream(const VertexBufferStream& _stream);

		/// Replace the complete set atomically with respect to validation.
		VertexBufferValidationStatus setStreams(
			  const VertexBufferStream* _streams
			, uint32_t _count
			);

		VertexBufferValidationStatus removeStream(uint16_t _stream);
		void clear();

		VertexBufferValidationStatus setPolicy(const VertexBufferAlignmentPolicy& _policy);
		VertexBufferAlignmentPolicy policy() const;

		VertexBufferValidationResult validate() const;

		uint32_t streamCount() const;
		uint64_t generation() const;
		size_t snapshotBytes() const { return kScratchDescriptorBytes; }

	private:
		mutable std::mutex m_mutex;
		VertexBufferAlignmentPolicy m_policy;
		VertexBufferStream m_streams[kVertexBufferValidationMaxStreams];
		uint32_t m_count;
		uint64_t m_generation;
	};

	using VertexBufferValidation   = VertexBufferValidationResult;
	using VertexBufferStreamView   = VertexBufferStream;
	using VertexBufferDescriptor   = VertexBufferStream;
	using VertexStreamDescriptor   = VertexBufferStream;
	using VertexBufferAlignment    = VertexBufferAlignmentValidator;
	using VertexBufferAlignmentStatus = VertexBufferValidationStatus;
	using VertexBufferAlignmentResult = VertexBufferValidationResult;
	using VertexBufferValidator    = VertexBufferAlignmentValidator;

} // namespace bgfx

#endif // BGFX_VERTEX_BUFFER_ALIGNMENT_H_HEADER_GUARD
