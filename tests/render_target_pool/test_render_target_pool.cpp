#include "render_target_pool.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <string_view>
#include <vector>

using namespace render_target_pool;

namespace
{

int g_failures = 0;
bool g_quick = false;

#define RT_CHECK(condition)                                                                                  \
	do                                                                                                       \
	{                                                                                                        \
		if (!(condition))                                                                                    \
		{                                                                                                    \
			++g_failures;                                                                                    \
			std::printf("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition);                         \
		}                                                                                                    \
	} while (0)

#define RT_CHECK_EQ(actual, expected)                                                                       \
	do                                                                                                       \
	{                                                                                                        \
		const auto rt_actual = (actual);                                                                     \
		const auto rt_expected = (expected);                                                                 \
		if (!(rt_actual == rt_expected))                                                                     \
		{                                                                                                    \
			++g_failures;                                                                                    \
			std::printf("CHECK EQ FAILED %s:%d: %s=%llu expected %llu\n", __FILE__, __LINE__, #actual,       \
				static_cast<unsigned long long>(rt_actual),                                                  \
				static_cast<unsigned long long>(rt_expected));                                              \
		}                                                                                                    \
	} while (0)

#define RT_CHECK_NE(actual, expected)                                                                      \
	do                                                                                                       \
	{                                                                                                        \
		const auto rt_actual_ne = (actual);                                                                  \
		const auto rt_expected_ne = (expected);                                                              \
		if (rt_actual_ne == rt_expected_ne)                                                                   \
		{                                                                                                    \
			++g_failures;                                                                                    \
			std::printf("CHECK NE FAILED %s:%d: %s equals %llu\n", __FILE__, __LINE__, #actual,             \
				static_cast<unsigned long long>(rt_actual_ne));                                             \
		}                                                                                                    \
	} while (0)

struct MockTargetState
{
	RenderTargetDesc desc{};
	uint64_t content = 0;
};

class MockRenderTargetBackend final : public IRenderTargetBackend
{
public:
	std::atomic<uint64_t> createCalls{0};
	std::atomic<uint64_t> destroyCalls{0};
	std::atomic<uint64_t> failureCalls{0};
	std::atomic<bool> failAllCreates{false};

	bool create(
		  const RenderTargetDesc& _desc
		, NativeRenderTarget& _target
		, char* _errorMessage
		, std::size_t _errorCapacity
	) noexcept override
	{
		++createCalls;
		if (failAllCreates.load())
		{
			++failureCalls;
			if (nullptr != _errorMessage && 0 != _errorCapacity)
			{
				std::snprintf(_errorMessage, _errorCapacity, "injected backend creation failure");
			}
			return false;
		}

		const uint64_t id = nextId.fetch_add(1, std::memory_order_relaxed);
		{
			std::lock_guard<std::mutex> lock(mutex);
			targets.emplace(id, MockTargetState{_desc, 0});
		}

		_target.value = id;
		return true;
	}

	void destroy(NativeRenderTarget _target) noexcept override
	{
		if (!_target.valid())
		{
			return;
		}

		++destroyCalls;
		std::lock_guard<std::mutex> lock(mutex);
		targets.erase(_target.value);
	}

	void writeContent(uint64_t _targetId, uint64_t _content)
	{
		std::lock_guard<std::mutex> lock(mutex);
		auto it = targets.find(_targetId);
		if (targets.end() != it)
		{
			it->second.content = _content;
		}
	}

	uint64_t readContent(uint64_t _targetId)
	{
		std::lock_guard<std::mutex> lock(mutex);
		auto it = targets.find(_targetId);
		return targets.end() == it ? UINT64_MAX : it->second.content;
	}

	RenderTargetDesc descriptorOf(uint64_t _targetId)
	{
		std::lock_guard<std::mutex> lock(mutex);
		auto it = targets.find(_targetId);
		return targets.end() == it ? RenderTargetDesc{} : it->second.desc;
	}

	uint32_t liveCount()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return static_cast<uint32_t>(targets.size());
	}

	bool contains(uint64_t _targetId)
	{
		std::lock_guard<std::mutex> lock(mutex);
		return targets.find(_targetId) != targets.end();
	}

private:
	std::mutex mutex;
	std::unordered_map<uint64_t, MockTargetState> targets;
	std::atomic<uint64_t> nextId{1};
};

class ActiveTargetTracker
{
public:
	bool add(uint64_t _targetId)
	{
		std::lock_guard<std::mutex> lock(mutex);
		return active.insert(_targetId).second;
	}

	void remove(uint64_t _targetId)
	{
		std::lock_guard<std::mutex> lock(mutex);
		active.erase(_targetId);
	}

	std::size_t size()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return active.size();
	}

private:
	std::mutex mutex;
	std::unordered_set<uint64_t> active;
};

struct CallbackState
{
	std::atomic<uint64_t> calls{0};
	std::atomic<int> lastResult{static_cast<int>(AcquireResult::Ok)};
};

void testErrorCallback(void* _userData, AcquireResult _result, const char*) noexcept
{
	CallbackState* state = static_cast<CallbackState*>(_userData);
	state->calls.fetch_add(1, std::memory_order_relaxed);
	state->lastResult.store(static_cast<int>(_result), std::memory_order_relaxed);
}

RenderTargetDesc makeDesc(uint32_t _width, uint32_t _height, uint32_t _format = 1)
{
	RenderTargetDesc desc;
	desc.width = _width;
	desc.height = _height;
	desc.format = _format;
	desc.flags = UINT64_C(0x100000000);
	desc.samples = 1;
	desc.layers = 1;
	desc.depthStencil = false;
	return desc;
}

void testSinglePass()
{
	std::printf("[test] single pass acquisition and overwrite\n");
	MockRenderTargetBackend backend;
	PoolConfig config;
	config.maxTargets = 8;
	RenderTargetPool pool(backend, config);

	const RenderTargetDesc desc = makeDesc(128, 128, 11);

	Lease first;
	RT_CHECK_EQ(pool.acquire(desc, first), AcquireResult::Ok);
	RT_CHECK(first.valid());
	RT_CHECK(!first.reused);
	RT_CHECK_EQ(first.target.value, 1u);
	RT_CHECK_EQ(backend.liveCount(), 1u);

	backend.writeContent(first.target.value, 0x1111);
	RT_CHECK_EQ(backend.readContent(first.target.value), 0x1111u);

	PoolDiagnostics diag = pool.diagnostics();
	RT_CHECK_EQ(diag.acquireCalls, 1u);
	RT_CHECK_EQ(diag.acquireCreates, 1u);
	RT_CHECK_EQ(diag.acquireHits, 0u);
	RT_CHECK_EQ(diag.leasedCount, 1u);
	RT_CHECK_EQ(pool.release(first), ReleaseResult::Ok);

	diag = pool.diagnostics();
	RT_CHECK_EQ(diag.releaseOk, 1u);
	RT_CHECK_EQ(diag.availableCount, 1u);
	RT_CHECK_EQ(diag.leasedCount, 0u);

	Lease second;
	RT_CHECK_EQ(pool.acquire(desc, second), AcquireResult::Ok);
	RT_CHECK(second.reused);
	RT_CHECK_EQ(second.target.value, first.target.value);

	backend.writeContent(second.target.value, 0x2222);
	RT_CHECK_EQ(backend.readContent(second.target.value), 0x2222u);
	RT_CHECK(backend.readContent(second.target.value) != 0x1111);

	RT_CHECK_EQ(pool.release(second), ReleaseResult::Ok);
	pool.shutdown();
	RT_CHECK_EQ(backend.liveCount(), 0u);
	RT_CHECK_EQ(backend.destroyCalls.load(), 1u);
}

void testMultiPassChain()
{
	std::printf("[test] multi-pass chain dependency lifetime\n");
	MockRenderTargetBackend backend;
	PoolConfig config;
	config.maxTargets = 12;
	RenderTargetPool pool(backend, config);
	ActiveTargetTracker tracker;

	const RenderTargetDesc chainDesc = makeDesc(256, 256, 21);
	constexpr uint32_t kChainLength = 7;
	const uint32_t frameCount = g_quick ? 40u : 240u;
	uint64_t aliasViolations = 0;

	for (uint32_t frame = 1; frame <= frameCount; ++frame)
	{
		Lease current;
		RT_CHECK_EQ(pool.acquire(chainDesc, current), AcquireResult::Ok);
		if (!tracker.add(current.target.value))
		{
			++aliasViolations;
		}

		uint64_t expectedTag = static_cast<uint64_t>(frame) * 100000u + 1u;
		backend.writeContent(current.target.value, expectedTag);

		for (uint32_t pass = 1; pass < kChainLength; ++pass)
		{
			Lease next;
			RT_CHECK_EQ(pool.acquire(chainDesc, next), AcquireResult::Ok);
			if (!tracker.add(next.target.value))
			{
				++aliasViolations;
			}

			const uint64_t inputTag = backend.readContent(current.target.value);
			RT_CHECK_EQ(inputTag, expectedTag);

			expectedTag += 1000u + pass;
			backend.writeContent(next.target.value, expectedTag);

			tracker.remove(current.target.value);
			RT_CHECK_EQ(pool.release(current), ReleaseResult::Ok);
			current = next;
		}

		RT_CHECK_EQ(backend.readContent(current.target.value), expectedTag);
		tracker.remove(current.target.value);
		RT_CHECK_EQ(pool.release(current), ReleaseResult::Ok);
	}

	RT_CHECK_EQ(aliasViolations, 0u);
	RT_CHECK_EQ(tracker.size(), 0u);
	const PoolDiagnostics diag = pool.diagnostics();
	RT_CHECK(diag.acquireHits > frameCount * (kChainLength - 2));
	RT_CHECK_EQ(diag.releaseOk, static_cast<uint64_t>(frameCount) * kChainLength);
	RT_CHECK(diag.targetCount <= config.maxTargets);
	RT_CHECK_EQ(backend.liveCount(), diag.targetCount);
}

void testCrossFrameReuseAndBarrier()
{
	std::printf("[test] cross-frame reuse and explicit retirement barrier\n");
	MockRenderTargetBackend immediateBackend;
	PoolConfig immediateConfig;
	immediateConfig.maxTargets = 4;
	RenderTargetPool immediatePool(immediateBackend, immediateConfig);
	const RenderTargetDesc desc = makeDesc(64, 64, 31);
	uint64_t expectedId = 0;

	for (uint32_t frame = 1; frame <= 120; ++frame)
	{
		Lease lease;
		RT_CHECK_EQ(immediatePool.acquire(desc, lease), AcquireResult::Ok);
		if (1 == frame)
		{
			expectedId = lease.target.value;
			RT_CHECK(!lease.reused);
		}
		else
		{
			RT_CHECK(lease.reused);
			RT_CHECK_EQ(lease.target.value, expectedId);
		}

		const uint64_t tag = static_cast<uint64_t>(frame) * 7919u;
		immediateBackend.writeContent(lease.target.value, tag);
		RT_CHECK_EQ(immediateBackend.readContent(lease.target.value), tag);
		RT_CHECK_EQ(immediatePool.release(lease), ReleaseResult::Ok);
	}

	RT_CHECK(immediatePool.diagnostics().acquireHits >= 119u);

	MockRenderTargetBackend barrierBackend;
	PoolConfig barrierConfig;
	barrierConfig.maxTargets = 4;
	barrierConfig.framePolicy = FrameReusePolicy::RetireOnFrameAdvance;
	RenderTargetPool barrierPool(barrierBackend, barrierConfig);

	barrierPool.beginFrame(1);
	Lease frameOne;
	RT_CHECK_EQ(barrierPool.acquire(desc, frameOne), AcquireResult::Ok);
	const uint64_t frameOneTarget = frameOne.target.value;
	barrierBackend.writeContent(frameOneTarget, 0x1001);
	RT_CHECK_EQ(barrierPool.release(frameOne), ReleaseResult::Ok);

	barrierPool.beginFrame(2);
	Lease frameTwo;
	RT_CHECK_EQ(barrierPool.acquire(desc, frameTwo), AcquireResult::Ok);
	RT_CHECK(!frameTwo.reused);
	RT_CHECK_NE(frameTwo.target.value, frameOneTarget);
	barrierBackend.writeContent(frameTwo.target.value, 0x2002);
	RT_CHECK_EQ(barrierPool.release(frameTwo), ReleaseResult::Ok);

	barrierPool.advanceFrame(1);
	barrierPool.beginFrame(3);
	Lease frameThree;
	RT_CHECK_EQ(barrierPool.acquire(desc, frameThree), AcquireResult::Ok);
	RT_CHECK(frameThree.reused);
	RT_CHECK_EQ(frameThree.target.value, frameOneTarget);
	RT_CHECK_EQ(barrierPool.release(frameThree), ReleaseResult::Ok);

	barrierPool.advanceFrame(2);
	barrierPool.beginFrame(4);
	Lease frameFour;
	RT_CHECK_EQ(barrierPool.acquire(desc, frameFour), AcquireResult::Ok);
	RT_CHECK(frameFour.reused);
	RT_CHECK_EQ(frameFour.target.value, frameTwo.target.value);
	RT_CHECK_EQ(barrierPool.release(frameFour), ReleaseResult::Ok);

	const PoolDiagnostics barrierDiag = barrierPool.diagnostics();
	RT_CHECK_EQ(barrierDiag.quarantineRetirements, 2u);
	RT_CHECK_EQ(barrierDiag.rejectedCapacity, 0u);
}

void testSizeChanges()
{
	std::printf("[test] size, format and flag changes use distinct descriptors\n");
	MockRenderTargetBackend backend;
	PoolConfig config;
	config.maxTargets = 16;
	RenderTargetPool pool(backend, config);

	const uint32_t widths[] = {128, 256, 256, 64, 128};
	const uint32_t heights[] = {128, 128, 256, 64, 128};
	uint64_t savedOldTarget = 0;

	for (uint32_t index = 0; index < 5; ++index)
	{
		RenderTargetDesc desc = makeDesc(widths[index], heights[index], 41);
		Lease lease;
		RT_CHECK_EQ(pool.acquire(desc, lease), AcquireResult::Ok);
		RT_CHECK_EQ(lease.desc.width, widths[index]);
		RT_CHECK_EQ(lease.desc.height, heights[index]);

		const uint64_t marker = 0x5000u + index;
		backend.writeContent(lease.target.value, marker);
		RT_CHECK_EQ(backend.readContent(lease.target.value), marker);

		if (0 == index)
		{
			savedOldTarget = lease.target.value;
		}
		if (4 == index)
		{
			RT_CHECK(lease.reused);
			RT_CHECK_EQ(lease.target.value, savedOldTarget);
		}

		RT_CHECK_EQ(pool.release(lease), ReleaseResult::Ok);
	}

	RT_CHECK(backend.contains(savedOldTarget));

	RenderTargetDesc sameSizeDifferentFormat = makeDesc(128, 128, 42);
	Lease differentFormat;
	RT_CHECK_EQ(pool.acquire(sameSizeDifferentFormat, differentFormat), AcquireResult::Ok);
	RT_CHECK(!differentFormat.reused);
	RT_CHECK_NE(differentFormat.target.value, savedOldTarget);
	RT_CHECK_EQ(pool.release(differentFormat), ReleaseResult::Ok);

	const uint32_t cycleCount = g_quick ? 200u : 2000u;
	constexpr uint32_t variantCount = 8;
	for (uint32_t frame = 0; frame < cycleCount; ++frame)
	{
		const uint32_t variant = frame % variantCount;
		RenderTargetDesc desc = makeDesc(64u + variant * 16u, 48u + variant * 8u, 51);
		Lease lease;
		RT_CHECK_EQ(pool.acquire(desc, lease), AcquireResult::Ok);
		RT_CHECK(backend.liveCount() <= config.maxTargets);
		RT_CHECK_EQ(pool.release(lease), ReleaseResult::Ok);
		RT_CHECK(pool.targetCount() <= config.maxTargets);
	}

	RT_CHECK_EQ(pool.targetCount(), 13u);
}

void testHardCapAndRejection()
{
	std::printf("[test] hard target cap, eviction and configuration clamping\n");
	MockRenderTargetBackend backend;
	PoolConfig config;
	config.maxTargets = 4;
	RenderTargetPool pool(backend, config);

	Lease leases[4];
	for (uint32_t index = 0; index < 4; ++index)
	{
		const RenderTargetDesc desc = makeDesc(32, 32, 60 + index);
		RT_CHECK_EQ(pool.acquire(desc, leases[index]), AcquireResult::Ok);
	}
	RT_CHECK_EQ(pool.targetCount(), 4u);
	RT_CHECK_EQ(backend.liveCount(), 4u);

	Lease extra;
	RT_CHECK_EQ(pool.acquire(makeDesc(32, 32, 99), extra), AcquireResult::CapacityExceeded);
	RT_CHECK(!extra.valid());
	RT_CHECK_EQ(backend.createCalls.load(), 4u);
	RT_CHECK_EQ(pool.diagnostics().rejectedCapacity, 1u);

	const uint64_t victimTarget = leases[0].target.value;
	RT_CHECK_EQ(pool.release(leases[0]), ReleaseResult::Ok);

	Lease replacement;
	RT_CHECK_EQ(pool.acquire(makeDesc(32, 32, 99), replacement), AcquireResult::Ok);
	RT_CHECK(replacement.reused);
	RT_CHECK_EQ(pool.targetCount(), 4u);
	RT_CHECK_EQ(backend.liveCount(), 4u);
	RT_CHECK(!backend.contains(victimTarget));
	RT_CHECK_EQ(pool.diagnostics().acquireEvictions, 1u);

	for (uint32_t index = 1; index < 4; ++index)
	{
		RT_CHECK_EQ(pool.release(leases[index]), ReleaseResult::Ok);
	}
	RT_CHECK_EQ(pool.release(replacement), ReleaseResult::Ok);
	pool.shutdown();
	RT_CHECK_EQ(backend.liveCount(), 0u);

	MockRenderTargetBackend noEvictionBackend;
	PoolConfig noEvictionConfig;
	noEvictionConfig.maxTargets = 2;
	noEvictionConfig.evictIdleTargets = false;
	RenderTargetPool noEvictionPool(noEvictionBackend, noEvictionConfig);

	Lease first;
	Lease second;
	RT_CHECK_EQ(noEvictionPool.acquire(makeDesc(16, 16, 1), first), AcquireResult::Ok);
	RT_CHECK_EQ(noEvictionPool.acquire(makeDesc(16, 16, 2), second), AcquireResult::Ok);

	Lease blocked;
	RT_CHECK_EQ(noEvictionPool.acquire(makeDesc(16, 16, 3), blocked), AcquireResult::CapacityExceeded);
	RT_CHECK_EQ(noEvictionPool.release(first), ReleaseResult::Ok);

	Lease newKey;
	RT_CHECK_EQ(noEvictionPool.acquire(makeDesc(16, 16, 3), newKey), AcquireResult::CapacityExceeded);

	Lease sameKey;
	RT_CHECK_EQ(noEvictionPool.acquire(makeDesc(16, 16, 1), sameKey), AcquireResult::Ok);
	RT_CHECK(sameKey.reused);
	RT_CHECK_EQ(sameKey.target.value, first.target.value);

	RT_CHECK_EQ(noEvictionPool.release(second), ReleaseResult::Ok);
	RT_CHECK_EQ(noEvictionPool.release(sameKey), ReleaseResult::Ok);

	MockRenderTargetBackend hugeConfigBackend;
	PoolConfig hugeConfig;
	hugeConfig.maxTargets = 100000;
	RenderTargetPool hugePool(hugeConfigBackend, hugeConfig);
	RT_CHECK_EQ(hugePool.capacity(), kHardMaxTargets);
	RT_CHECK(hugePool.diagnostics().configAdjustments >= 1u);

	PoolConfig zeroConfig;
	zeroConfig.maxTargets = 0;
	RenderTargetPool zeroPool(hugeConfigBackend, zeroConfig);
	RT_CHECK_EQ(zeroPool.capacity(), kDefaultMaxTargets);
}

void testInvalidAndForgedRequests()
{
	std::printf("[test] invalid descriptors, forged leases and duplicate release\n");
	MockRenderTargetBackend backend;
	CallbackState callbackState;
	PoolConfig config;
	config.maxTargets = 8;
	config.errorCallback = &testErrorCallback;
	config.errorUserData = &callbackState;
	RenderTargetPool pool(backend, config);

	Lease invalidLease;
	RT_CHECK_EQ(pool.acquire(makeDesc(0, 64, 1), invalidLease), AcquireResult::InvalidDescriptor);
	RT_CHECK(!invalidLease.valid());
	RT_CHECK_EQ(pool.acquire(makeDesc(64, 0, 1), invalidLease), AcquireResult::InvalidDescriptor);
	RT_CHECK_EQ(pool.acquire(makeDesc(UINT32_MAX, 64, 1), invalidLease), AcquireResult::DimensionTooLarge);
	RT_CHECK_EQ(pool.acquire(makeDesc(100000, 100000, 1), invalidLease), AcquireResult::DimensionTooLarge);

	Lease lease;
	RenderTargetDesc zeroSamples = makeDesc(64, 64, 1);
	zeroSamples.samples = 0;
	RT_CHECK_EQ(pool.acquire(zeroSamples, lease), AcquireResult::InvalidDescriptor);

	RenderTargetDesc tooManySamples = makeDesc(64, 64, 1);
	tooManySamples.samples = 17;
	RT_CHECK_EQ(pool.acquire(tooManySamples, lease), AcquireResult::DimensionTooLarge);

	RenderTargetDesc tooManyLayers = makeDesc(64, 64, 1);
	tooManyLayers.layers = 5000;
	RT_CHECK_EQ(pool.acquire(tooManyLayers, lease), AcquireResult::DimensionTooLarge);

	RT_CHECK_EQ(backend.createCalls.load(), 0u);
	RT_CHECK(callbackState.calls.load() >= 7u);

	Lease valid;
	RT_CHECK_EQ(pool.acquire(makeDesc(64, 64, 77), valid), AcquireResult::Ok);
	const uint64_t validToken = valid.token;

	Lease emptyFake;
	RT_CHECK_EQ(pool.release(emptyFake), ReleaseResult::InvalidLease);

	Lease wrongSlot;
	wrongSlot.token = 0x123456789abcdef0ULL;
	wrongSlot.slot = 999999;
	RT_CHECK_EQ(pool.release(wrongSlot), ReleaseResult::InvalidLease);

	Lease wrongToken = valid;
	wrongToken.token ^= UINT64_C(0x0123456789abcdef);
	RT_CHECK_EQ(pool.release(wrongToken), ReleaseResult::InvalidLease);
	RT_CHECK_EQ(valid.token, validToken);

	RT_CHECK_EQ(pool.release(valid), ReleaseResult::Ok);
	RT_CHECK_EQ(pool.release(valid), ReleaseResult::DuplicateRelease);

	Lease copyOne;
	Lease copyTwo;
	RT_CHECK_EQ(pool.acquire(makeDesc(64, 64, 78), copyOne), AcquireResult::Ok);
	copyTwo = copyOne;
	RT_CHECK_EQ(pool.release(copyOne), ReleaseResult::Ok);
	RT_CHECK_EQ(pool.release(copyTwo), ReleaseResult::DuplicateRelease);

	pool.shutdown();
	RT_CHECK_EQ(pool.release(copyOne), ReleaseResult::PoolShutdown);

	const PoolDiagnostics diag = pool.diagnostics();
	RT_CHECK(diag.releaseInvalid >= 3u);
	RT_CHECK(diag.releaseDuplicate >= 2u);
	RT_CHECK(diag.lastError[0] != '\0');
}

void testConcurrentAllocation()
{
	std::printf("[test] concurrent allocation has no alias or data race\n");
	MockRenderTargetBackend backend;
	PoolConfig config;
	config.maxTargets = 16;
	RenderTargetPool pool(backend, config);
	ActiveTargetTracker tracker;

	constexpr uint32_t threadCount = 16;
	const uint32_t iterations = g_quick ? 120u : 700u;
	std::atomic<uint64_t> successes{0};
	std::atomic<uint64_t> failures{0};
	std::atomic<uint64_t> aliasViolations{0};
	std::atomic<uint64_t> releaseFailures{0};

	std::vector<std::thread> threads;
	threads.reserve(threadCount);
	for (uint32_t thread = 0; thread < threadCount; ++thread)
	{
		threads.emplace_back([&, thread]()
		{
			for (uint32_t iteration = 0; iteration < iterations; ++iteration)
			{
				const RenderTargetDesc desc = makeDesc(
					64 + static_cast<uint32_t>((thread + iteration) % 4) * 16u
					, 48 + static_cast<uint32_t>(iteration % 3) * 16u
					, 91
				);
				Lease lease;
				const AcquireResult result = pool.acquire(desc, lease);
				if (AcquireResult::Ok != result)
				{
					failures.fetch_add(1, std::memory_order_relaxed);
					continue;
				}

				if (!tracker.add(lease.target.value))
				{
					aliasViolations.fetch_add(1, std::memory_order_relaxed);
				}

				const uint64_t tag = (static_cast<uint64_t>(thread) << 32) | iteration;
				backend.writeContent(lease.target.value, tag);
				RT_CHECK_EQ(backend.readContent(lease.target.value), tag);

				std::this_thread::yield();

				tracker.remove(lease.target.value);
				if (ReleaseResult::Ok != pool.release(lease))
				{
					releaseFailures.fetch_add(1, std::memory_order_relaxed);
				}
				successes.fetch_add(1, std::memory_order_relaxed);
			}
		});
	}

	for (std::thread& thread : threads)
	{
		thread.join();
	}

	RT_CHECK_EQ(aliasViolations.load(), 0u);
	RT_CHECK_EQ(releaseFailures.load(), 0u);
	RT_CHECK_EQ(successes.load(), static_cast<uint64_t>(threadCount) * iterations);
	RT_CHECK_EQ(failures.load(), 0u);
	RT_CHECK_EQ(tracker.size(), 0u);
	RT_CHECK(pool.targetCount() <= config.maxTargets);
	RT_CHECK_EQ(backend.liveCount(), pool.targetCount());
}

void testConcurrentReleasesAndReaders()
{
	std::printf("[test] concurrent duplicate releases and diagnostic readers\n");
	MockRenderTargetBackend backend;
	PoolConfig config;
	config.maxTargets = 8;
	RenderTargetPool pool(backend, config);

	Lease shared;
	RT_CHECK_EQ(pool.acquire(makeDesc(96, 96, 101), shared), AcquireResult::Ok);

	constexpr uint32_t threadCount = 8;
	const uint32_t iterations = g_quick ? 200u : 1200u;
	std::atomic<uint64_t> okReleases{0};
	std::atomic<uint64_t> duplicateReleases{0};
	std::atomic<uint64_t> invalidReleases{0};
	std::atomic<uint64_t> diagnosticReads{0};

	std::vector<std::thread> threads;
	threads.reserve(threadCount + 1);

	for (uint32_t thread = 0; thread < threadCount; ++thread)
	{
		threads.emplace_back([&, thread]()
		{
			for (uint32_t iteration = 0; iteration < iterations; ++iteration)
			{
				const ReleaseResult result = pool.release(shared);
				if (ReleaseResult::Ok == result)
				{
					okReleases.fetch_add(1, std::memory_order_relaxed);
				}
				else if (ReleaseResult::DuplicateRelease == result)
				{
					duplicateReleases.fetch_add(1, std::memory_order_relaxed);
				}
				else
				{
					invalidReleases.fetch_add(1, std::memory_order_relaxed);
				}

				Lease forged;
				forged.token = UINT64_C(0xdeadbeef00000000) + thread * 1000u + iteration;
				forged.slot = static_cast<uint32_t>(thread);
				if (ReleaseResult::InvalidLease == pool.release(forged))
				{
					invalidReleases.fetch_add(1, std::memory_order_relaxed);
				}
			}
		});
	}

	threads.emplace_back([&]()
	{
		for (uint32_t iteration = 0; iteration < iterations; ++iteration)
		{
			PoolDiagnostics diag = pool.diagnostics();
			(void)diag.targetCount;
			++diagnosticReads;
			std::this_thread::yield();
		}
	});

	for (std::thread& thread : threads)
	{
		thread.join();
	}

	RT_CHECK_EQ(okReleases.load(), 1u);
	RT_CHECK_EQ(duplicateReleases.load(), static_cast<uint64_t>(threadCount) * iterations - 1u);
	RT_CHECK(diagnosticReads.load() == iterations);
	RT_CHECK_EQ(pool.diagnostics().releaseDuplicate, duplicateReleases.load());
	RT_CHECK(pool.diagnostics().releaseInvalid >= invalidReleases.load());

	pool.shutdown();
}

void testLeaseGuardAndBackendFailure()
{
	std::printf("[test] RAII guard and backend failure observability\n");
	MockRenderTargetBackend backend;
	PoolConfig config;
	config.maxTargets = 4;
	RenderTargetPool pool(backend, config);

	{
		Lease lease;
		RT_CHECK_EQ(pool.acquire(makeDesc(32, 32, 111), lease), AcquireResult::Ok);
		LeaseGuard guard(pool, lease);
		RT_CHECK(guard.lease().valid());
		RT_CHECK_EQ(pool.diagnostics().leasedCount, 1u);
	}

	RT_CHECK_EQ(pool.diagnostics().releaseOk, 1u);

	backend.failAllCreates.store(true);
	Lease failed;
	RT_CHECK_EQ(pool.acquire(makeDesc(32, 32, 112), failed), AcquireResult::BackendCreationFailed);
	RT_CHECK(!failed.valid());
	RT_CHECK_EQ(pool.diagnostics().rejectedBackend, 1u);
	RT_CHECK_EQ(pool.targetCount(), 1u);
	RT_CHECK_EQ(backend.liveCount(), 1u);

	backend.failAllCreates.store(false);
	Lease recovered;
	RT_CHECK_EQ(pool.acquire(makeDesc(32, 32, 113), recovered), AcquireResult::Ok);
	RT_CHECK_EQ(pool.targetCount(), 2u);
	RT_CHECK_EQ(pool.release(recovered), ReleaseResult::Ok);
}

} // namespace

int main(int argc, char** argv)
{
	for (int index = 1; index < argc; ++index)
	{
		if (std::string_view(argv[index]) == "--quick")
		{
			g_quick = true;
		}
	}

	testSinglePass();
	testMultiPassChain();
	testCrossFrameReuseAndBarrier();
	testSizeChanges();
	testHardCapAndRejection();
	testInvalidAndForgedRequests();
	testConcurrentAllocation();
	testConcurrentReleasesAndReaders();
	testLeaseGuardAndBackendFailure();

	if (0 == g_failures)
	{
		std::printf("RENDER_TARGET_POOL: RESULT: PASS\n");
		return 0;
	}

	std::printf("RENDER_TARGET_POOL: RESULT: FAIL (%d checks failed)\n", g_failures);
	return 1;
}
