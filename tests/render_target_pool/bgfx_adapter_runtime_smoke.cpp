#include "render_target_pool_bgfx.h"

#include <cstdio>

int main()
{
	using namespace render_target_pool;

	bgfx::Init init;
	init.type = bgfx::RendererType::Noop;
	init.swapChain.width = 256;
	init.swapChain.height = 256;
	init.reset = BGFX_RESET_NONE;

	if (!bgfx::init(init))
	{
		std::fprintf(stderr, "bgfx Noop initialization failed\n");
		return 10;
	}

	int failures = 0;
	{
		bgfx_adapter::BgfxRenderTargetBackend backend;
		PoolConfig config;
		config.maxTargets = 8;
		RenderTargetPool pool(backend, config);

		RenderTargetDesc desc;
		desc.width = 256;
		desc.height = 256;
		desc.format = static_cast<uint32_t>(bgfx::TextureFormat::RGBA8);
		desc.flags = BGFX_TEXTURE_RT
			| BGFX_SAMPLER_U_CLAMP
			| BGFX_SAMPLER_V_CLAMP;
		desc.samples = 1;
		desc.layers = 1;

		for (uint32_t frame = 0; frame < 5; ++frame)
		{
			pool.beginFrame(frame);

			Lease lease;
			const AcquireResult result = pool.acquire(desc, lease);
			if (AcquireResult::Ok != result)
			{
				std::fprintf(stderr, "pool acquire failed: %s\n",
					RenderTargetPool::acquireResultName(result));
				++failures;
				break;
			}

			const bgfx::FrameBufferHandle frameBuffer =
				bgfx_adapter::toFrameBufferHandle(lease.target);
			if (!bgfx::isValid(frameBuffer))
			{
				std::fprintf(stderr, "adapter returned invalid bgfx frame buffer\n");
				++failures;
				break;
			}

			bgfx::setViewRect(0, 0, 0, 256, 256);
			bgfx::setViewFrameBuffer(0, frameBuffer);
			bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x12345678u, 1.0f, 0);
			bgfx::touch(0);
			(void)bgfx::frame();

			if (ReleaseResult::Ok != pool.release(lease))
			{
				std::fprintf(stderr, "pool release failed\n");
				++failures;
				break;
			}
		}

		const PoolDiagnostics diagnostics = pool.diagnostics();
		std::printf("bgfx runtime smoke: acquires=%llu hits=%llu creates=%llu releases=%llu\n",
			static_cast<unsigned long long>(diagnostics.acquireCalls),
			static_cast<unsigned long long>(diagnostics.acquireHits),
			static_cast<unsigned long long>(diagnostics.acquireCreates),
			static_cast<unsigned long long>(diagnostics.releaseOk));

		if (failures == 0 && diagnostics.acquireHits < 4)
		{
			std::fprintf(stderr, "expected cross-frame pool hits through bgfx adapter\n");
			++failures;
		}

		pool.shutdown();
		(void)bgfx::frame();
		(void)bgfx::frame();
	}

	bgfx::shutdown();

	if (0 == failures)
	{
		std::printf("BGFX_ADAPTER_RUNTIME_SMOKE: PASS\n");
		return 0;
	}

	std::printf("BGFX_ADAPTER_RUNTIME_SMOKE: FAIL (%d)\n", failures);
	return 1;
}
