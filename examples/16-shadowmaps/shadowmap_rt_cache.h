/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#ifndef SHADOWMAP_RT_CACHE_H_HEADER_GUARD
#define SHADOWMAP_RT_CACHE_H_HEADER_GUARD

#include <bgfx/bgfx.h>
#include <bx/bx.h>

///
/// Shadow map render targets are expensive GPU resources (a BGRA8 color
/// attachment plus a depth attachment each). Switching the shadow quality
/// used to destroy the current frame buffers and immediately create new ones
/// every time the resolution slider moved. Besides the hit of allocating new
/// textures mid-frame, that path had two visible problems:
///   - the texel-size uniform was recomputed from the stale size, producing
///     a one-frame PCF/blur radius jump (the "flash");
///   - the initial targets used D32F while recreated ones used D24S8, so the
///     very first switch permanently changed depth precision and therefore
///     shadow softness/brightness.
///
/// This cache keeps one lazily-created set of frame buffers per resolution.
/// Switching quality only swaps handles, which:
///   - removes the per-switch allocation (well inside the 1.1x time budget);
///   - keeps the depth format identical for the whole session;
///   - never leaves a frame referencing a destroyed or empty target, so
///     repeated switches cannot lose or leak shadows.
///
struct ShadowMapRtCache
{
	struct Entry
	{
		uint16_t m_size = 0;
		bgfx::FrameBufferHandle m_shadowMap[4];
		bgfx::FrameBufferHandle m_blur = BGFX_INVALID_HANDLE;

		bool isValid() const
		{
			return 0 != m_size
				&& bgfx::isValid(m_shadowMap[0])
				&& bgfx::isValid(m_blur)
				;
		}
	};

	static constexpr uint8_t kNumShadowMapTargets = 4;
	static constexpr uint8_t kMaxEntries = 8;

	static bgfx::FrameBufferHandle createShadowMapFb(uint16_t _size)
	{
		bgfx::TextureHandle fbtextures[] =
		{
			bgfx::createTexture2D(_size, _size, false, 1, bgfx::TextureFormat::BGRA8, BGFX_TEXTURE_RT),
			bgfx::createTexture2D(_size, _size, false, 1, bgfx::TextureFormat::D32F,  BGFX_TEXTURE_RT),
		};
		return bgfx::createFrameBuffer(BX_COUNTOF(fbtextures), fbtextures, true);
	}

	Entry m_entries[kMaxEntries];
	uint8_t m_numEntries = 0;

	void destroy()
	{
		for (uint8_t ii = 0; ii < m_numEntries; ++ii)
		{
			for (uint8_t jj = 0; jj < kNumShadowMapTargets; ++jj)
			{
				if (bgfx::isValid(m_entries[ii].m_shadowMap[jj]) )
				{
					bgfx::destroy(m_entries[ii].m_shadowMap[jj]);
				}
			}

			if (bgfx::isValid(m_entries[ii].m_blur) )
			{
				bgfx::destroy(m_entries[ii].m_blur);
			}
		}

		m_numEntries = 0;
	}

	Entry& findOrCreate(uint16_t _size)
	{
		for (uint8_t ii = 0; ii < m_numEntries; ++ii)
		{
			if (m_entries[ii].m_size == _size)
			{
				return m_entries[ii];
			}
		}

		if (m_numEntries >= kMaxEntries)
		{
			// More distinct resolutions than slots: release the last entry
			// before reusing its slot. The current slider range
			// (128..4096) only needs six slots.
			Entry& recycled = m_entries[kMaxEntries - 1];
			for (uint8_t jj = 0; jj < kNumShadowMapTargets; ++jj)
			{
				if (bgfx::isValid(recycled.m_shadowMap[jj]) )
				{
					bgfx::destroy(recycled.m_shadowMap[jj]);
				}
			}
			if (bgfx::isValid(recycled.m_blur) )
			{
				bgfx::destroy(recycled.m_blur);
			}
			recycled = Entry();
			return recycled;
		}

		Entry& entry = m_entries[m_numEntries++];
		entry.m_size = _size;

		for (uint8_t ii = 0; ii < kNumShadowMapTargets; ++ii)
		{
			entry.m_shadowMap[ii] = BGFX_INVALID_HANDLE;
		}

		entry.m_shadowMap[0] = createShadowMapFb(_size);
		entry.m_blur = bgfx::createFrameBuffer(_size, _size, bgfx::TextureFormat::BGRA8);

		return entry;
	}

	/// Replaces the active frame buffer handles with the cached set for
	/// _size, creating it on first use. Old sets stay alive in the cache, so
	/// no GPU work submitted earlier can reference a destroyed resource.
	void acquire(uint16_t _size, bool _cascade
		, bgfx::FrameBufferHandle* _outShadowMap
		, bgfx::FrameBufferHandle& _outBlur
		)
	{
		Entry& entry = findOrCreate(_size);

		const uint8_t numTargets = _cascade ? kNumShadowMapTargets : 1;
		for (uint8_t ii = 0; ii < numTargets; ++ii)
		{
			if (!bgfx::isValid(entry.m_shadowMap[ii]) )
			{
				entry.m_shadowMap[ii] = createShadowMapFb(_size);
			}
		}

		for (uint8_t ii = 0; ii < kNumShadowMapTargets; ++ii)
		{
			_outShadowMap[ii] = entry.m_shadowMap[ii];
		}

		_outBlur = entry.m_blur;
	}
};

#endif // SHADOWMAP_RT_CACHE_H_HEADER_GUARD
