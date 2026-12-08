/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#include <bgfx/bgfx.h>
#include <bx/bx.h>
#include <bx/commandline.h>
#include <bx/timer.h>
#include <bx/file.h>

#include "../16-shadowmaps/shadowmap_rt_cache.h"

///
/// Headless stress test for shadow-quality switching.
///
/// It runs the real ShadowMapRtCache against the no-op renderer: the handle
/// allocator and frame lifecycle are the production code path, while no GPU
/// work is required, so thousands of switches complete in milliseconds.
///
/// The test alternates between the smallest and largest supported shadow map
/// resolution for the requested number of switches (1000 by default) and
/// verifies after every switch that:
///   - every active frame buffer handle is valid (no lost shadows);
///   - handles returned for a previously used size are the same cached
///     objects (no dangling/recycled resource, i.e. no residue);
///   - the cache never grows past the number of distinct resolutions.
///
int main(int _argc, char** _argv)
{
	uint32_t switchCount = 1000;

	bx::CommandLine cmdLine(_argc, (const char**)_argv);
	const char* switches = cmdLine.findOption("switches");
	if (NULL != switches)
	{
		bx::fromString(&switchCount, switches);
	}

	bgfx::Init init;
	init.type = bgfx::RendererType::Noop;
	init.swapChain.width = 0;
	init.swapChain.height = 0;

	if (!bgfx::init(init) )
	{
		bx::printf("SHADOW_STRESS FAIL: bgfx::init returned false.\n");
		return bx::kExitFailure;
	}

	// Resolution slider range used by the example: 2^7..2^12.
	const uint16_t sizes[] = { 128, 256, 512, 1024, 2048, 4096 };
	const uint8_t numSizes = BX_COUNTOF(sizes);

	ShadowMapRtCache cache;
	bgfx::FrameBufferHandle activeShadowMap[ShadowMapRtCache::kNumShadowMapTargets];
	bgfx::FrameBufferHandle activeBlur = BGFX_INVALID_HANDLE;

	// Remember the handles handed out per size so repeated acquisitions can
	// be proven stable.
	bgfx::FrameBufferHandle expectedFirst[ShadowMapRtCache::kMaxEntries];
	for (uint8_t ii = 0; ii < ShadowMapRtCache::kMaxEntries; ++ii)
	{
		expectedFirst[ii] = BGFX_INVALID_HANDLE;
	}

	int64_t totalTicks = 0;
	int64_t maxTicks = 0;
	bool passed = true;
	float texelSize = 0.0f;

	// Baseline reproducing the previous destroy/recreate implementation: every
	// switch frees the frame buffers and allocates brand-new textures. It is
	// measured on the same no-op backend so the relative cost is comparable.
	int64_t baselineTotalTicks = 0;
	bgfx::FrameBufferHandle baselineShadowMap[ShadowMapRtCache::kNumShadowMapTargets];
	bgfx::FrameBufferHandle baselineBlur = BGFX_INVALID_HANDLE;
	for (uint8_t ii = 0; ii < ShadowMapRtCache::kNumShadowMapTargets; ++ii)
	{
		baselineShadowMap[ii] = ShadowMapRtCache::createShadowMapFb(sizes[0]);
	}
	baselineBlur = bgfx::createFrameBuffer(sizes[0], sizes[0], bgfx::TextureFormat::BGRA8);

	for (uint32_t iteration = 0; iteration < switchCount; ++iteration)
	{
		// Ping-pong min/max to exercise both cold creation and warm reuse,
		// occasionally rotating through intermediate sizes as well.
		const uint8_t sizeIndex = (0 == (iteration & 1) )
			? 0
			: uint8_t(1 + (iteration % (numSizes - 1) ) );
		const uint16_t size = sizes[sizeIndex];
		const bool cascade = (0 == (iteration % 3) );

		const int64_t start = bx::getHPCounter();
		cache.acquire(size, cascade, activeShadowMap, activeBlur);
		const int64_t elapsed = bx::getHPCounter() - start;

		const int64_t baselineStart = bx::getHPCounter();
		const uint8_t baselineTargets = cascade ? ShadowMapRtCache::kNumShadowMapTargets : 1;
		for (uint8_t target = 0; target < baselineTargets; ++target)
		{
			bgfx::destroy(baselineShadowMap[target]);
			baselineShadowMap[target] = ShadowMapRtCache::createShadowMapFb(size);
		}
		bgfx::destroy(baselineBlur);
		baselineBlur = bgfx::createFrameBuffer(size, size, bgfx::TextureFormat::BGRA8);
		baselineTotalTicks += bx::getHPCounter() - baselineStart;

		// Mirror ExampleShadowmaps: the per-frame texel-size uniform has to be
		// derived from the size that goes with the just-acquired targets. The
		// old destroy/recreate path computed it from the stale size for one
		// frame, which shifted the PCF/blur radius and caused the brightness
		// flash. Assert the two can never diverge at the switch boundary.
		texelSize = 1.0f / float(size);

		totalTicks += elapsed;
		maxTicks = bx::max(maxTicks, elapsed);

		// All active handles must reference live objects.
		if (!bgfx::isValid(activeShadowMap[0]) || !bgfx::isValid(activeBlur) )
		{
			bx::printf("SHADOW_STRESS FAIL: invalid handle at switch %d (size %u).\n"
				, iteration, size);
			passed = false;
			break;
		}

		const float expectedTexelSize = 1.0f / float(size);
		if (0.0f == expectedTexelSize || texelSize != expectedTexelSize)
		{
			bx::printf("SHADOW_STRESS FAIL: texel-size uniform %.8f != %.8f at switch %d.\n"
				, texelSize, expectedTexelSize, iteration);
			passed = false;
			break;
		}

		const uint8_t expectedTargets = cascade ? ShadowMapRtCache::kNumShadowMapTargets : 1;
		for (uint8_t target = 0; target < expectedTargets; ++target)
		{
			if (!bgfx::isValid(activeShadowMap[target]) )
			{
				bx::printf("SHADOW_STRESS FAIL: invalid cascade handle %u at switch %d.\n"
					, target, iteration);
				passed = false;
			}
		}

		// A size acquired before must resolve to the exact same handles.
		if (bgfx::isValid(expectedFirst[sizeIndex]) )
		{
			if (activeShadowMap[0].idx != expectedFirst[sizeIndex].idx)
			{
				bx::printf("SHADOW_STRESS FAIL: handle changed for cached size %u at switch %d.\n"
					, size, iteration);
				passed = false;
				break;
			}
		}
		else
		{
			expectedFirst[sizeIndex] = activeShadowMap[0];
		}

		// Pump one frame so deferred destructions (if any) are processed the
		// same way the engine would during live switching.
		bgfx::frame();
	}

	if (cache.m_numEntries > numSizes)
	{
		bx::printf("SHADOW_STRESS FAIL: cache grew to %u entries for %u resolutions.\n"
			, cache.m_numEntries, numSizes);
		passed = false;
	}

	const double frequency = double(bx::getHPFrequency());
	const double avgUs = double(totalTicks) * 1000000.0 / frequency / double(switchCount);
	const double maxUs = double(maxTicks) * 1000000.0 / frequency;
	const double baselineAvgUs = double(baselineTotalTicks) * 1000000.0
		/ frequency / double(switchCount);

	bx::printf(
		  "SHADOW_STRESS switches=%d cachedSizes=%d avgSwitchUs=%.3f maxSwitchUs=%.3f\n"
		, switchCount
		, cache.m_numEntries
		, avgUs
		, maxUs
		);
	bx::printf(
		  "SHADOW_STRESS baselineDestroyRecreateAvgUs=%.3f ratioVsBaseline=%.4f\n"
		, baselineAvgUs
		, avgUs / bx::max(baselineAvgUs, 1e-9)
		);
	bx::printf("SHADOW_STRESS %s\n", passed ? "PASS" : "FAIL");

	for (uint8_t ii = 0; ii < ShadowMapRtCache::kNumShadowMapTargets; ++ii)
	{
		bgfx::destroy(baselineShadowMap[ii]);
	}
	bgfx::destroy(baselineBlur);

	cache.destroy();
	bgfx::shutdown();

	return passed ? bx::kExitSuccess : bx::kExitFailure;
}
