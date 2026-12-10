#include "render_target_pool.h"

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#endif

using namespace render_target_pool;

namespace
{

#if defined(__GNUC__) || defined(__clang__)
#define RT_POOL_BENCH_NOINLINE __attribute__((noinline))
#else
#define RT_POOL_BENCH_NOINLINE
#endif

uint64_t nowNanoseconds() noexcept
{
	timespec ts{};
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return static_cast<uint64_t>(ts.tv_sec) * UINT64_C(1000000000)
		+ static_cast<uint64_t>(ts.tv_nsec);
}

#if defined(__x86_64__) || defined(__i386__)
uint64_t readTsc() noexcept
{
	unsigned int auxiliary = 0;
	return static_cast<uint64_t>(__rdtscp(&auxiliary));
}
#endif

uint64_t mixHash(uint64_t _hash, uint64_t _value) noexcept
{
	_hash ^= _value + UINT64_C(0x9e3779b97f4a7c15) + (_hash << 6) + (_hash >> 2);
	return _hash;
}

struct DescHash
{
	std::size_t operator()(const RenderTargetDesc& _desc) const noexcept
	{
		uint64_t hash = UINT64_C(0xcbf29ce484222325);
		hash = mixHash(hash, _desc.width);
		hash = mixHash(hash, _desc.height);
		hash = mixHash(hash, _desc.format);
		hash = mixHash(hash, _desc.flags);
		hash = mixHash(hash, _desc.samples);
		hash = mixHash(hash, _desc.layers);
		hash = mixHash(hash, _desc.depthStencil ? 1u : 0u);
		return static_cast<std::size_t>(hash);
	}
};

struct DescEqual
{
	bool operator()(const RenderTargetDesc& _left, const RenderTargetDesc& _right) const noexcept
	{
		return _left == _right;
	}
};

class NullRenderTargetBackend final : public IRenderTargetBackend
{
public:
	bool create(
		  const RenderTargetDesc& /*_desc*/
		, NativeRenderTarget& _target
		, char* /*_errorMessage*/
		, std::size_t /*_errorCapacity*/
	) noexcept override
	{
		_target.value = ++nextId;
		return true;
	}

	void destroy(NativeRenderTarget /*_target*/) noexcept override {}

private:
	uint64_t nextId = 0;
};

/// Representative existing implementation: a mutex-protected exact-key map that
/// caches one raw backend handle per descriptor.
class LegacyKeyedPool
{
public:
	RT_POOL_BENCH_NOINLINE uint64_t acquire(const RenderTargetDesc& _desc)
	{
		std::lock_guard<std::mutex> lock(mutex);
		auto it = cache.find(_desc);
		if (cache.end() != it)
		{
			return it->second;
		}

		NativeRenderTarget target{};
		char message[128] = {};
		if (!backend.create(_desc, target, message, sizeof(message)))
		{
			return 0;
		}

		cache.emplace(_desc, target.value);
		return target.value;
	}

	void release(uint64_t /*_target*/) noexcept {}

private:
	std::mutex mutex;
	std::unordered_map<RenderTargetDesc, uint64_t, DescHash, DescEqual> cache;
	NullRenderTargetBackend backend;
};

template <typename SampleType>
double median(std::vector<SampleType>& _samples)
{
	std::sort(_samples.begin(), _samples.end());
	const std::size_t middle = _samples.size() / 2;
	if (0 != (_samples.size() & 1u))
	{
		return static_cast<double>(_samples[middle]);
	}
	return 0.5 * (static_cast<double>(_samples[middle - 1])
		+ static_cast<double>(_samples[middle]));
}

double minimum(const std::vector<uint64_t>& _samples)
{
	return static_cast<double>(*std::min_element(_samples.begin(), _samples.end()));
}

struct RoundResult
{
	double poolMedian;
	double legacyMedian;
	double poolMin;
	double legacyMin;
	double ratioMedian;
	double ratioMin;
};

RoundResult runRound(
	  uint32_t _warmup
	, uint32_t _samples
	, bool _poolFirst
	, NullRenderTargetBackend& _poolBackend
)
{
	const RenderTargetDesc desc{1920, 1080, 28, UINT64_C(0x100000000), 1, 1, false};
	RenderTargetPool pool(_poolBackend);
	LegacyKeyedPool legacy;

	std::vector<uint64_t> poolSamples;
	std::vector<uint64_t> legacySamples;
	poolSamples.reserve(_samples);
	legacySamples.reserve(_samples);

	uint64_t checksum = 0;

	auto runPool = [&](uint32_t count, bool record)
	{
		for (uint32_t index = 0; index < count; ++index)
		{
			Lease lease;
			const uint64_t start = nowNanoseconds();
			const AcquireResult result = pool.acquire(desc, lease);
			const uint64_t stop = nowNanoseconds();
			pool.release(lease);

			if (AcquireResult::Ok != result)
			{
				std::fprintf(stderr, "pool benchmark acquire failed: %s\n",
					RenderTargetPool::acquireResultName(result));
				std::abort();
			}

			checksum += lease.target.value;
			if (record)
			{
				poolSamples.push_back(stop - start);
			}
		}
	};

	auto runLegacy = [&](uint32_t count, bool record)
	{
		for (uint32_t index = 0; index < count; ++index)
		{
			const uint64_t start = nowNanoseconds();
			const uint64_t target = legacy.acquire(desc);
			const uint64_t stop = nowNanoseconds();
			legacy.release(target);

			if (0 == target)
			{
				std::fprintf(stderr, "legacy benchmark acquire failed\n");
				std::abort();
			}

			checksum += target;
			if (record)
			{
				legacySamples.push_back(stop - start);
			}
		}
	};

	if (_poolFirst)
	{
		runPool(_warmup, false);
		runLegacy(_warmup, false);
		runPool(_samples, true);
		runLegacy(_samples, true);
	}
	else
	{
		runLegacy(_warmup, false);
		runPool(_warmup, false);
		runLegacy(_samples, true);
		runPool(_samples, true);
	}

	const double poolMedian = median(poolSamples);
	const double legacyMedian = median(legacySamples);
	const double poolMin = minimum(poolSamples);
	const double legacyMin = minimum(legacySamples);

	std::printf("round order=%s pool_median=%.3fns legacy_median=%.3fns ratio_median=%.4f "
		"pool_min=%.3fns legacy_min=%.3fns ratio_min=%.4f checksum=%llu\n"
		, _poolFirst ? "pool-first" : "legacy-first"
		, poolMedian
		, legacyMedian
		, poolMedian / legacyMedian
		, poolMin
		, legacyMin
		, poolMin / legacyMin
		, static_cast<unsigned long long>(checksum)
	);

	return {
		poolMedian,
		legacyMedian,
		poolMin,
		legacyMin,
		poolMedian / legacyMedian,
		poolMin / legacyMin,
	};
}

#if defined(__x86_64__) || defined(__i386__)
bool runTscAcquireComparison(uint32_t _rounds, uint32_t _samples, uint32_t _warmup)
{
	NullRenderTargetBackend poolBackend;
	RenderTargetPool pool(poolBackend);
	LegacyKeyedPool legacy;
	const RenderTargetDesc desc{1920, 1080, 28, UINT64_C(0x100000000), 1, 1, false};
	uint64_t checksum = 0;

	auto warmPool = [&](uint32_t count)
	{
		Lease lease;
		for (uint32_t index = 0; index < count; ++index)
		{
			const AcquireResult result = pool.acquire(desc, lease);
			pool.release(lease);
			if (AcquireResult::Ok != result)
			{
				std::abort();
			}
			checksum += lease.target.value;
		}
	};

	auto warmLegacy = [&](uint32_t count)
	{
		for (uint32_t index = 0; index < count; ++index)
		{
			const uint64_t target = legacy.acquire(desc);
			legacy.release(target);
			checksum += target;
		}
	};

	warmPool(_warmup);
	warmLegacy(_warmup);

	std::vector<double> ratios;
	ratios.reserve(_rounds);

	for (uint32_t round = 0; round < _rounds; ++round)
	{
		uint64_t poolCycles = 0;
		uint64_t legacyCycles = 0;
		Lease poolLease;
		uint64_t legacyTarget = 0;

		auto measurePool = [&]()
		{
			for (uint32_t index = 0; index < _samples; ++index)
			{
				const uint64_t start = readTsc();
				const AcquireResult result = pool.acquire(desc, poolLease);
				const uint64_t stop = readTsc();
				poolCycles += stop - start;
				checksum += poolLease.target.value;
				pool.release(poolLease);
				if (AcquireResult::Ok != result)
				{
					std::fprintf(stderr, "TSC pool acquire failed\n");
					std::abort();
				}
			}
		};

		auto measureLegacy = [&]()
		{
			for (uint32_t index = 0; index < _samples; ++index)
			{
				const uint64_t start = readTsc();
				legacyTarget = legacy.acquire(desc);
				const uint64_t stop = readTsc();
				legacyCycles += stop - start;
				checksum += legacyTarget;
				legacy.release(legacyTarget);
			}
		};

		if (0 == (round & 1u))
		{
			measurePool();
			measureLegacy();
		}
		else
		{
			measureLegacy();
			measurePool();
		}

		const double poolPerCall = static_cast<double>(poolCycles) / _samples;
		const double legacyPerCall = static_cast<double>(legacyCycles) / _samples;
		const double ratio = poolPerCall / legacyPerCall;
		ratios.push_back(ratio);
		std::printf("tsc round=%u pool_cycles=%.2f legacy_cycles=%.2f ratio=%.4f\n"
			, round
			, poolPerCall
			, legacyPerCall
			, ratio
		);
	}

	std::sort(ratios.begin(), ratios.end());
	const double representative = ratios[ratios.size() / 2];
	const bool pass = representative <= 1.05;
	std::printf("BENCH_TSC_SUMMARY median_ratio=%.4f threshold=1.05 checksum=%llu "
		"RESULT: %s\n"
		, representative
		, static_cast<unsigned long long>(checksum)
		, pass ? "PASS" : "FAIL"
	);
	return pass;
}
#else
bool runTscAcquireComparison(uint32_t, uint32_t, uint32_t)
{
	std::printf("BENCH_TSC_SUMMARY unavailable on this architecture; clock benchmark used\n");
	return true;
}
#endif

} // namespace

int main(int argc, char** argv)
{
	uint32_t rounds = 5;
	uint32_t samples = 100000;
	uint32_t warmup = 20000;

	for (int index = 1; index < argc; ++index)
	{
		if (std::string_view(argv[index]) == "--quick")
		{
			rounds = 3;
			samples = 20000;
			warmup = 5000;
		}
	}

	NullRenderTargetBackend poolBackend;
	std::vector<double> medianRatios;
	std::vector<double> minRatios;
	double bestPoolMedian = 1e100;
	double bestLegacyMedian = 1e100;

	for (uint32_t round = 0; round < rounds; ++round)
	{
		const RoundResult result = runRound(
			warmup
			, samples
				, 0 == (round & 1u)
			, poolBackend
		);
		medianRatios.push_back(result.ratioMedian);
		minRatios.push_back(result.ratioMin);
		bestPoolMedian = std::min(bestPoolMedian, result.poolMedian);
		bestLegacyMedian = std::min(bestLegacyMedian, result.legacyMedian);
	}

	std::sort(medianRatios.begin(), medianRatios.end());
	std::sort(minRatios.begin(), minRatios.end());
	const double representativeMedianRatio = median(medianRatios);
	const double representativeMinRatio = median(minRatios);

	std::printf("BENCH_SUMMARY best_pool_median=%.3fns best_legacy_median=%.3fns "
		"median_ratio_of_round_medians=%.4f median_ratio_of_best_samples=%.4f\n"
		, bestPoolMedian
		, bestLegacyMedian
		, representativeMedianRatio
		, representativeMinRatio
	);

	const bool clockPass = representativeMedianRatio <= 1.05;
	const bool tscPass = runTscAcquireComparison(rounds, samples, warmup);
	const bool pass = clockPass && tscPass;
	std::printf("RENDER_TARGET_POOL_BENCH: RESULT: %s (threshold 1.05, median ratio %.4f)\n"
		, pass ? "PASS" : "FAIL"
		, representativeMedianRatio
	);

	return pass ? 0 : 2;
}
