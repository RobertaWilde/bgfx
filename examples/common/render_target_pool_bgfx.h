#ifndef RENDER_TARGET_POOL_BGFX_H_HEADER_GUARD
#define RENDER_TARGET_POOL_BGFX_H_HEADER_GUARD

#include "render_target_pool.h"

#include <bgfx/bgfx.h>

#include <cstdio>
#include <cstdint>

namespace render_target_pool::bgfx_adapter
{

/// Maps RenderTargetPool's opaque native handle to a bgfx frame buffer.
///
/// The stored value is biased by one because bgfx handle index zero is valid
/// while NativeRenderTarget::value uses zero as "invalid".
inline bgfx::FrameBufferHandle toFrameBufferHandle(NativeRenderTarget _target) noexcept
{
	return bgfx::FrameBufferHandle{static_cast<uint16_t>(_target.value - 1u)};
}

inline NativeRenderTarget fromFrameBufferHandle(bgfx::FrameBufferHandle _handle) noexcept
{
	return NativeRenderTarget{static_cast<uint64_t>(_handle.idx) + 1u};
}

/// Backend for ordinary single-layer 2D bgfx render targets.
///
/// Use RenderTargetDesc::format with bgfx::TextureFormat::Enum and flags with
/// BGFX_TEXTURE_RT / sampler flags. The adapter translates samples 2, 4, 8 and
/// 16 to the corresponding BGFX_TEXTURE_RT_MSAA_* flags when the caller did
/// not already encode an MSAA mode in flags.
class BgfxRenderTargetBackend final : public IRenderTargetBackend
{
public:
	bool create(
		  const RenderTargetDesc& _desc
		, NativeRenderTarget& _target
		, char* _errorMessage
		, std::size_t _errorCapacity
	) noexcept override
	{
		auto writeError = [&](const char* _message)
		{
			if (nullptr != _errorMessage && 0 != _errorCapacity)
			{
				std::snprintf(_errorMessage, _errorCapacity, "%s", _message);
			}
		};

		if (_desc.width > UINT16_MAX || _desc.height > UINT16_MAX)
		{
			writeError("bgfx 2D render target dimensions must fit uint16_t");
			return false;
		}

		if (1 != _desc.layers)
		{
			writeError("BgfxRenderTargetBackend supports single-layer 2D targets; use a custom backend for arrays");
			return false;
		}

		uint64_t textureFlags = _desc.flags;
		const uint64_t msaaMode = textureFlags & BGFX_TEXTURE_RT_MSAA_MASK;
		if (0 == msaaMode || BGFX_TEXTURE_RT == msaaMode)
		{
			switch (_desc.samples)
			{
			case 1:
				textureFlags |= BGFX_TEXTURE_RT;
				break;
			case 2:
				textureFlags |= BGFX_TEXTURE_RT_MSAA_X2;
				break;
			case 4:
				textureFlags |= BGFX_TEXTURE_RT_MSAA_X4;
				break;
			case 8:
				textureFlags |= BGFX_TEXTURE_RT_MSAA_X8;
				break;
			case 16:
				textureFlags |= BGFX_TEXTURE_RT_MSAA_X16;
				break;
			default:
				writeError("bgfx adapter supports sample counts 1, 2, 4, 8 and 16");
				return false;
			}
		}

		const bgfx::TextureFormat::Enum format = static_cast<bgfx::TextureFormat::Enum>(_desc.format);
		const bgfx::FrameBufferHandle frameBuffer = bgfx::createFrameBuffer(
			  static_cast<uint16_t>(_desc.width)
			, static_cast<uint16_t>(_desc.height)
			, format
			, textureFlags
		);

		if (!bgfx::isValid(frameBuffer))
		{
			writeError("bgfx::createFrameBuffer returned an invalid handle");
			return false;
		}

		_target = fromFrameBufferHandle(frameBuffer);
		return true;
	}

	void destroy(NativeRenderTarget _target) noexcept override
	{
		if (!_target.valid())
		{
			return;
		}

		bgfx::destroy(toFrameBufferHandle(_target));
	}
};

} // namespace render_target_pool::bgfx_adapter

#endif // RENDER_TARGET_POOL_BGFX_H_HEADER_GUARD
