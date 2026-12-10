#include "render_target_pool_bgfx.h"

int main()
{
	using namespace render_target_pool;

	bgfx_adapter::BgfxRenderTargetBackend backend;
	PoolConfig config;
	config.maxTargets = 4;
	RenderTargetPool pool(backend, config);

	const bgfx::FrameBufferHandle handle =
		bgfx_adapter::toFrameBufferHandle(NativeRenderTarget{1});

	return pool.capacity() == config.maxTargets && 0 == handle.idx ? 0 : 1;
}
