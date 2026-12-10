# Render Target Pool Component

`examples/common/render_target_pool.h` and `render_target_pool.cpp` are a
backend-agnostic, thread-safe render-target pool for post-processing chains.
`examples/common/render_target_pool_bgfx.h` is a header-only adapter for the
ordinary single-layer 2D `bgfx::createFrameBuffer(width, height, format, flags)`
path.

The component fixes the reuse hazard at the pool boundary:

- Exact descriptor identity includes width, height, format, flags, sample count,
  layer count and depth/stencil role. A resize or format/flag change never
  reuses an old target under a new key.
- Every successful acquire returns a unique lease token. A slot remains
  exclusively leased until that token is released; another acquirer cannot receive
  the same native target while the lease is active.
- Forged, foreign-pool, stale and duplicate release tokens are rejected and
  counted instead of touching pool state.
- The number of live backend targets is bounded by `PoolConfig::maxTargets`,
  clamped to `RenderTargetPool::kHardMaxTargets` (1024). At capacity, idle exact
  keys are reused first; otherwise an idle LRU target may be evicted, or the
  request returns `CapacityExceeded` when eviction is disabled/no idle slot exists.
- All pool state transitions use one mutex. Concurrent acquisition cannot insert
  or reuse the same slot twice; diagnostics can be read concurrently.

## Direct bgfx usage

```cpp
#include "render_target_pool.h"
#include "render_target_pool_bgfx.h"

using namespace render_target_pool;

bgfx_adapter::BgfxRenderTargetBackend backend;
PoolConfig config;
config.maxTargets = 128;
// config.framePolicy = FrameReusePolicy::RetireOnFrameAdvance;
RenderTargetPool pool(backend, config);

std::vector<Lease> frameLeases;
frameLeases.reserve(32);

for (uint64_t frame = 0; running; ++frame)
{
	pool.beginFrame(frame);

	RenderTargetDesc desc;
	desc.width = width;
	desc.height = height;
	desc.format = static_cast<uint32_t>(bgfx::TextureFormat::RGBA16F);
	desc.flags = BGFX_TEXTURE_RT
		| BGFX_SAMPLER_U_CLAMP
		| BGFX_SAMPLER_V_CLAMP;
	desc.samples = 1;
	desc.layers = 1;

	Lease target;
	const AcquireResult result = pool.acquire(desc, target);
	if (AcquireResult::Ok != result)
	{
		// Diagnostics and the optional PoolConfig::errorCallback explain why.
		// The pipeline must use a safe fallback or skip the post chain.
		continue;
	}

	frameLeases.push_back(target);
	const bgfx::FrameBufferHandle frameBuffer =
		bgfx_adapter::toFrameBufferHandle(target.target);

	bgfx::setViewFrameBuffer(viewId, frameBuffer);
	bgfx::setViewClear(viewId, BGFX_CLEAR_COLOR, clearColor, 1.0f, 0);
	// Record the full-screen pass and all textures that sample this target.

	bgfx::frame();

	// Keep leases alive until every pass in this frame graph has been recorded.
	for (Lease& lease : frameLeases)
	{
		pool.release(lease);
	}
	frameLeases.clear();
}
```

For a chain with sequential pass scopes, `LeaseGuard` releases a lease when its
dependency scope ends:

```cpp
Lease output;
if (pool.acquire(desc, output) == AcquireResult::Ok)
{
	LeaseGuard guard(pool, output);
	bgfx::setViewFrameBuffer(passView,
		bgfx_adapter::toFrameBufferHandle(output.target));
	// Submit pass. The lease is released at scope exit; do not keep a sampled
	// reference to this target beyond that scope.
}
```

## Frame synchronization

`FrameReusePolicy::Immediate` is the default and is appropriate for bgfx's
ordered command submission path when lease lifetimes correctly cover the pass
graph. Reusing a persistent render target on the next frame is normal; the
producing pass must clear it or fully overwrite every sampled pixel.

For backends with explicit fences or multiple asynchronous queues, use
`FrameReusePolicy::RetireOnFrameAdvance`. Released targets then stay
`Quarantined` until the renderer reports frame completion:

```cpp
pool.advanceFrame(completedFrameNumber);
```

The pool does not call GPU waits itself; a pool cannot safely infer GPU
completion from CPU scope alone. The lease and barrier APIs make the required
lifetime explicit and testable.

## Diagnostics and rejection

`pool.diagnostics()` returns counters for hits, creates, evictions, capacity and
backend failures, invalid/duplicate releases, frame retirements and current
state counts. `PoolConfig::errorCallback` receives every failed acquire with a
stable `AcquireResult` and message.

Common results:

- `InvalidDescriptor`: zero width/height/samples/layers.
- `DimensionTooLarge`: dimensions, layers or samples exceed `PoolConfig`.
- `CapacityExceeded`: all hard-capped slots are leased/quarantined and no idle
  target can be evicted.
- `BackendCreationFailed`: the backend rejected creation; the slot is returned
  to the free list and no target count leak remains.
- `InvalidLease` / `DuplicateRelease`: forged, foreign, stale or repeated token.

## Tests and benchmark

No third-party test framework is required.

```bash
cd /home/dev/feedback/uid76671
./scripts/verify-render-target-pool.sh
```

Or use CMake/CTest:

```bash
cmake -S tests/render_target_pool -B /tmp/rt-pool-cmake -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/rt-pool-cmake -j
ctest --test-dir /tmp/rt-pool-cmake --output-on-failure
```

Manual commands:

```bash
g++ -std=c++17 -O2 -Wall -Wextra -Wshadow -Werror \
  -Iexamples/common \
  tests/render_target_pool/test_render_target_pool.cpp \
  examples/common/render_target_pool.cpp -lpthread \
  -o /tmp/rt_pool_tests
/tmp/rt_pool_tests

g++ -std=c++17 -O3 -Wall -Wextra -Wshadow \
  -Iexamples/common \
  tests/render_target_pool/benchmark_render_target_pool.cpp \
  examples/common/render_target_pool.cpp -lpthread \
  -o /tmp/rt_pool_bench
/tmp/rt_pool_bench
```

The benchmark compares the pool's warm exact-key acquire path with a mutex
protected `std::unordered_map` keyed cache representing the simple existing
implementation. It prints median/min ratios and returns failure when the
round-median ratio exceeds `1.05`.

A real bgfx link and Noop-runtime check is available separately. It generates the
ignored `.build/` project, builds the release `bgfx`/`bimg`/`bx` static libraries,
links the adapter, and exercises five pooled acquires through
`bgfx::createFrameBuffer` and pool shutdown:

```bash
./scripts/verify-render-target-pool-bgfx.sh
```
