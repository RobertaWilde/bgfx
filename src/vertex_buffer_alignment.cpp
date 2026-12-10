#include <bgfx/vertex_buffer_alignment.h>

#include <cstring>

namespace bgfx
{
	const char* vertexBufferValidationStatusName(VertexBufferValidationStatus _status)
	{
		switch (_status)
		{
		case VertexBufferValidationStatus::Ok:                  return "Ok";
		case VertexBufferValidationStatus::InvalidDescriptor:   return "InvalidDescriptor";
		case VertexBufferValidationStatus::InvalidStride:       return "InvalidStride";
		case VertexBufferValidationStatus::InvalidAlignment:    return "InvalidAlignment";
		case VertexBufferValidationStatus::MisalignedOffset:    return "MisalignedOffset";
		case VertexBufferValidationStatus::OutOfBounds:         return "OutOfBounds";
		case VertexBufferValidationStatus::RangeOverflow:       return "RangeOverflow";
		case VertexBufferValidationStatus::TooManyStreams:      return "TooManyStreams";
		case VertexBufferValidationStatus::DuplicateStream:     return "DuplicateStream";
		case VertexBufferValidationStatus::VertexCountMismatch: return "VertexCountMismatch";
		case VertexBufferValidationStatus::AttributeExceedsStride: return "AttributeExceedsStride";
		case VertexBufferValidationStatus::AttributeCrossesVertex: return "AttributeCrossesVertex";
		case VertexBufferValidationStatus::StreamNotFound:      return "StreamNotFound";
		case VertexBufferValidationStatus::Busy:                return "Busy";
		default:                                                return "Unknown";
		}
	}

	VertexBufferAlignmentValidator::VertexBufferAlignmentValidator()
		: m_policy()
		, m_streams()
		, m_count(0)
		, m_generation(0)
	{
	}

	VertexBufferAlignmentValidator::VertexBufferAlignmentValidator(const VertexBufferAlignmentPolicy& _policy)
		: m_policy(_policy)
		, m_streams()
		, m_count(0)
		, m_generation(0)
	{
	}

	VertexBufferValidationStatus VertexBufferAlignmentValidator::updateStream(const VertexBufferStream& _stream)
	{
		std::lock_guard<std::mutex> lock(m_mutex);

		if (UINT16_MAX != _stream.stream)
		{
			for (uint32_t ii = 0; ii < m_count; ++ii)
			{
				if (uint32_t(_stream.stream) == detail::resolveStreamId(m_streams[ii], ii) )
				{
					m_streams[ii] = _stream;
					++m_generation;
					return VertexBufferValidationStatus::Ok;
				}
			}
		}

		if (m_count >= kMaxStreams)
		{
			return VertexBufferValidationStatus::TooManyStreams;
		}

		m_streams[m_count++] = _stream;
		++m_generation;
		return VertexBufferValidationStatus::Ok;
	}

	VertexBufferValidationStatus VertexBufferAlignmentValidator::setStreams(
		  const VertexBufferStream* _streams
		, uint32_t _count
		)
	{
		if (0 != _count
		&&  NULL == _streams)
		{
			return VertexBufferValidationStatus::InvalidDescriptor;
		}

		if (_count > kMaxStreams)
		{
			return VertexBufferValidationStatus::TooManyStreams;
		}

		std::lock_guard<std::mutex> lock(m_mutex);
		if (0 != _count)
		{
			std::memcpy(m_streams, _streams, sizeof(VertexBufferStream) * _count);
		}
		m_count = _count;
		++m_generation;
		return VertexBufferValidationStatus::Ok;
	}

	VertexBufferValidationStatus VertexBufferAlignmentValidator::removeStream(uint16_t _stream)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (uint32_t ii = 0; ii < m_count; ++ii)
		{
			if (uint32_t(_stream) == detail::resolveStreamId(m_streams[ii], ii) )
			{
				for (uint32_t jj = ii + 1; jj < m_count; ++jj)
				{
					m_streams[jj - 1] = m_streams[jj];
				}
				--m_count;
				++m_generation;
				return VertexBufferValidationStatus::Ok;
			}
		}

		return VertexBufferValidationStatus::StreamNotFound;
	}

	void VertexBufferAlignmentValidator::clear()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_count = 0;
		++m_generation;
	}

	VertexBufferValidationStatus VertexBufferAlignmentValidator::setPolicy(const VertexBufferAlignmentPolicy& _policy)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_policy = _policy;
		++m_generation;
		return VertexBufferValidationStatus::Ok;
	}

	VertexBufferAlignmentPolicy VertexBufferAlignmentValidator::policy() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_policy;
	}

	VertexBufferValidationResult VertexBufferAlignmentValidator::validate() const
	{
		VertexBufferAlignmentPolicy policy;
		VertexBufferStream streams[kMaxStreams];
		uint32_t count = 0;
		uint64_t generation = 0;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			policy     = m_policy;
			count      = m_count;
			generation = m_generation;
			if (0 != count)
			{
				std::memcpy(streams, m_streams, sizeof(VertexBufferStream) * count);
			}
		}

		VertexBufferValidationResult result = validateVertexBufferStreams(streams, count, policy);
		result.generation = generation;
		return result;
	}

	uint32_t VertexBufferAlignmentValidator::streamCount() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_count;
	}

	uint64_t VertexBufferAlignmentValidator::generation() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_generation;
	}

} // namespace bgfx
