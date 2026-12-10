#include "resource_test_support.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

struct Config {
	uint32_t count = rp::kRequiredResourceCount;
	uint32_t threads = rp::kDefaultThreadCount;
	uint32_t rounds = 21;
	uint32_t warmup = 3;
	uint32_t payloadSize = 128;
	uint32_t frames = 501;
	uint32_t chunkSize = 16;
	bool quick = false;
};

struct PrepMetric {
	bool ok = false;
	double medianNs = 0.0;
	double p99Ns = 0.0;
	double minNs = 0.0;
	double maxNs = 0.0;
	long peakRssKb = 0;
	uint64_t mismatchCount = 0;
	uint64_t legacyCorrupt = 0;
	char message[160]{};
};

struct FrameMetric {
	bool ok = false;
	double p50Ns = 0.0;
	double p99Ns = 0.0;
	double medianNs = 0.0;
	uint64_t sink = 0;
	char message[160]{};
};

double sampleNs(const std::vector<double>& samples, double percentile)
{
	return rp_test::percentileNs(samples, percentile);
}

void fillWorkload(rp::ResourceRegistry& registry, uint32_t count, uint32_t payloadSize)
{
	for (uint32_t index = 0; index < count; ++index) {
		rp::ResourceSpec spec = rp_test::specForIndex(index, payloadSize);
		registry.add(std::make_shared<rp::SourceAsset>(std::move(spec)));
	}
}

std::vector<rp::ResourceHandle> makeHandles(uint32_t count)
{
	return rp_test::handlesForIndices(count);
}

PrepMetric runSafePreparation(const Config& config)
{
	PrepMetric metric;
	rp::ResourcePreparationSystem system(config.threads);
	std::vector<rp::ResourceHandle> handles = makeHandles(config.count);
	fillWorkload(system.registry(), config.count, config.payloadSize);

	rp::PrepareOptions options;
	options.chunkSize = config.chunkSize;
	options.validateOnPrepare = false;

	std::vector<double> samples;
	samples.reserve(config.rounds);
	uint64_t mismatchCount = 0;

	for (uint32_t round = 0; round < config.warmup + config.rounds; ++round) {
		const double start = rp_test::nowSeconds();
		rp::PrepareOutcome outcome = system.prepare(handles, rp::CancellationToken{}, options);
		const double elapsedNs = (rp_test::nowSeconds() - start) * 1.0e9;

		if (outcome.status != rp::PrepareStatus::Ok || !outcome.batch) {
			std::snprintf(metric.message, sizeof(metric.message),
				"safe prepare status=%s", rp::toString(outcome.status));
			return metric;
		}
		if (round >= config.warmup) {
			samples.push_back(elapsedNs);
		}
		if (!outcome.batch->verify(handles)) {
			++mismatchCount;
		}
	}

	metric.ok = mismatchCount == 0;
	metric.medianNs = sampleNs(samples, 0.50);
	metric.p99Ns = sampleNs(samples, 0.99);
	metric.minNs = *std::min_element(samples.begin(), samples.end());
	metric.maxNs = *std::max_element(samples.begin(), samples.end());
	metric.mismatchCount = mismatchCount;
	if (!metric.ok) {
		std::snprintf(metric.message, sizeof(metric.message), "safe batch verification failed");
	}
	return metric;
}

PrepMetric runSerialPreparation(const Config& config)
{
	PrepMetric metric;
	rp::ResourceRegistry registry;
	std::vector<rp::ResourceHandle> handles = makeHandles(config.count);
	fillWorkload(registry, config.count, config.payloadSize);

	rp::PrepareOptions options;
	options.validateOnPrepare = false;

	std::vector<double> samples;
	samples.reserve(config.rounds);
	uint64_t mismatchCount = 0;

	for (uint32_t round = 0; round < config.warmup + config.rounds; ++round) {
		const double start = rp_test::nowSeconds();
		rp::PrepareOutcome outcome = rp::prepareBatchSerial(handles, registry,
			rp::CancellationToken{}, options);
		const double elapsedNs = (rp_test::nowSeconds() - start) * 1.0e9;

		if (outcome.status != rp::PrepareStatus::Ok || !outcome.batch) {
			std::snprintf(metric.message, sizeof(metric.message),
				"serial prepare status=%s", rp::toString(outcome.status));
			return metric;
		}
		if (round >= config.warmup) {
			samples.push_back(elapsedNs);
		}
		if (!outcome.batch->verify(handles)) {
			++mismatchCount;
		}
	}

	metric.ok = mismatchCount == 0;
	metric.medianNs = sampleNs(samples, 0.50);
	metric.p99Ns = sampleNs(samples, 0.99);
	metric.minNs = *std::min_element(samples.begin(), samples.end());
	metric.maxNs = *std::max_element(samples.begin(), samples.end());
	metric.mismatchCount = mismatchCount;
	return metric;
}

void writeLegacySharedChunk(uint32_t begin,
	uint32_t end,
	const std::vector<rp::ResourceHandle>& handles,
	rp::ResourceRegistry& registry,
	rp::ResourceDescriptor& sharedBlock,
	std::vector<rp::ResourceDescriptor>& output)
{
	for (uint32_t index = begin; index < end; ++index) {
		rp::ResourceRegistry::AcquireResult asset = registry.acquire(handles[index]);
		if (!asset.asset) {
			continue;
		}
		rp::populateDescriptor(sharedBlock, handles[index], *asset.asset);
		output[index] = sharedBlock;
	}
}

uint64_t countLegacyCorruption(const std::vector<rp::ResourceHandle>& handles,
	rp::ResourceRegistry& registry,
	const std::vector<rp::ResourceDescriptor>& output)
{
	uint64_t corrupt = 0;
	for (uint32_t index = 0; index < output.size(); ++index) {
		rp::ResourceRegistry::AcquireResult asset = registry.acquire(handles[index]);
		if (!asset.asset || !rp::verifyDescriptor(output[index], handles[index], *asset.asset)) {
			++corrupt;
		}
	}
	return corrupt;
}

PrepMetric runLegacyPreparation(const Config& config)
{
	PrepMetric metric;
	rp::ResourceRegistry registry;
	std::vector<rp::ResourceHandle> handles = makeHandles(config.count);
	fillWorkload(registry, config.count, config.payloadSize);

	rp_test::ParallelRunner runner(config.threads);
	rp::ResourceDescriptor sharedBlock{};
	std::vector<rp::ResourceDescriptor> output(config.count);
	std::vector<double> samples;
	samples.reserve(config.rounds);
	uint64_t corruptTotal = 0;
	for (uint32_t round = 0; round < config.warmup + config.rounds; ++round) {
		const double start = rp_test::nowSeconds();
		runner.run(config.count, config.chunkSize, [&](uint32_t begin, uint32_t end, uint32_t) {
			writeLegacySharedChunk(begin, end, handles, registry, sharedBlock, output);
		});
		const double elapsedNs = (rp_test::nowSeconds() - start) * 1.0e9;
		if (round >= config.warmup) {
			samples.push_back(elapsedNs);
		}
		const uint64_t corrupt = countLegacyCorruption(handles, registry, output);
		if (round >= config.warmup) {
			corruptTotal += corrupt;
		}
	}

	metric.ok = true;
	metric.medianNs = sampleNs(samples, 0.50);
	metric.p99Ns = sampleNs(samples, 0.99);
	metric.minNs = *std::min_element(samples.begin(), samples.end());
	metric.maxNs = *std::max_element(samples.begin(), samples.end());
	metric.legacyCorrupt = corruptTotal;
	return metric;
}

FrameMetric runSafeFramePressure(const Config& config)
{
	FrameMetric metric;
	rp::ResourcePreparationSystem system(config.threads);
	std::vector<rp::ResourceHandle> handles = makeHandles(config.count);
	fillWorkload(system.registry(), config.count, config.payloadSize);

	rp::PrepareOptions initialOptions;
	initialOptions.validateOnPrepare = true;
	rp::PrepareOutcome published = system.prepare(handles, rp::CancellationToken{}, initialOptions);
	if (published.status != rp::PrepareStatus::Ok || !published.batch) {
		std::snprintf(metric.message, sizeof(metric.message), "initial safe batch failed");
		return metric;
	}

	rp::CancellationSource loaderCancel;
	std::thread loader([&] {
		rp::PrepareOptions options;
		options.chunkSize = config.chunkSize;
		options.validateOnPrepare = false;
		while (!loaderCancel.isCanceled()) {
			rp::PrepareOutcome next = system.prepare(handles, loaderCancel.token(), options);
			if (next.status != rp::PrepareStatus::Ok) {
				break;
			}
		}
	});

	std::vector<double> frameNs;
	frameNs.reserve(config.frames);
	uint64_t sink = 0;
	for (uint32_t frame = 0; frame < config.frames; ++frame) {
		const double start = rp_test::nowSeconds();
		sink += rp_test::consumeFrame(*published.batch);
		frameNs.push_back((rp_test::nowSeconds() - start) * 1.0e9);
	}

	loaderCancel.cancel();
	loader.join();

	metric.ok = true;
	metric.medianNs = sampleNs(frameNs, 0.50);
	metric.p50Ns = metric.medianNs;
	metric.p99Ns = sampleNs(frameNs, 0.99);
	metric.sink = sink;
	return metric;
}

FrameMetric runLegacyFramePressure(const Config& config)
{
	FrameMetric metric;
	rp::ResourceRegistry registry;
	std::vector<rp::ResourceHandle> handles = makeHandles(config.count);
	fillWorkload(registry, config.count, config.payloadSize);

	rp::PrepareOptions initialOptions;
	initialOptions.validateOnPrepare = true;
	rp::PrepareOutcome published = rp::prepareBatchSerial(handles, registry,
		rp::CancellationToken{}, initialOptions);
	if (published.status != rp::PrepareStatus::Ok || !published.batch) {
		std::snprintf(metric.message, sizeof(metric.message), "initial legacy baseline batch failed");
		return metric;
	}

	rp_test::ParallelRunner legacyRunner(config.threads);
	rp::ResourceDescriptor legacySharedBlock{};
	std::vector<rp::ResourceDescriptor> legacyOutput(config.count);
	std::atomic<bool> stopLoader{false};
	std::thread loader([&] {
		while (!stopLoader.load(std::memory_order_acquire)) {
			legacyRunner.run(config.count, config.chunkSize,
				[&](uint32_t begin, uint32_t end, uint32_t) {
					writeLegacySharedChunk(begin, end, handles, registry,
						legacySharedBlock, legacyOutput);
				});
		}
	});

	std::vector<double> frameNs;
	frameNs.reserve(config.frames);
	uint64_t sink = 0;
	for (uint32_t frame = 0; frame < config.frames; ++frame) {
		const double start = rp_test::nowSeconds();
		sink += rp_test::consumeFrame(*published.batch);
		frameNs.push_back((rp_test::nowSeconds() - start) * 1.0e9);
	}

	stopLoader.store(true, std::memory_order_release);
	loader.join();

	metric.ok = true;
	metric.medianNs = sampleNs(frameNs, 0.50);
	metric.p50Ns = metric.medianNs;
	metric.p99Ns = sampleNs(frameNs, 0.99);
	metric.sink = sink;
	return metric;
}

#if defined(__linux__)
template <typename Function>
PrepMetric forkMeasure(Function&& function)
{
	int pipefd[2];
	if (pipe(pipefd) != 0) {
		PrepMetric failed;
		std::snprintf(failed.message, sizeof(failed.message), "pipe failed: %s", std::strerror(errno));
		return failed;
	}

	const pid_t child = fork();
	if (child == 0) {
		close(pipefd[0]);
		PrepMetric metric = function();
		struct rusage usage{};
		if (getrusage(RUSAGE_SELF, &usage) == 0) {
			metric.peakRssKb = usage.ru_maxrss;
		}
		ssize_t written = 0;
		while (written < static_cast<ssize_t>(sizeof(metric))) {
			const ssize_t result = write(pipefd[1],
				reinterpret_cast<const char*>(&metric) + written,
				sizeof(metric) - static_cast<size_t>(written));
			if (result <= 0) {
				break;
			}
			written += result;
		}
		close(pipefd[1]);
		_exit(metric.ok ? 0 : 2);
	}

	close(pipefd[1]);
	PrepMetric metric{};
	size_t received = 0;
	while (received < sizeof(metric)) {
		const ssize_t result = read(pipefd[0],
			reinterpret_cast<char*>(&metric) + received,
			sizeof(metric) - received);
		if (result <= 0) {
			break;
		}
		received += static_cast<size_t>(result);
	}
	close(pipefd[0]);

	int status = 0;
	waitpid(child, &status, 0);
	if (received != sizeof(metric) || !WIFEXITED(status)) {
		metric.ok = false;
		std::snprintf(metric.message, sizeof(metric.message), "measurement child failed");
	}
	return metric;
}
#else
template <typename Function>
PrepMetric forkMeasure(Function&& function)
{
	return function();
}
#endif

bool passes(double actual, double limit)
{
	return actual <= limit;
}

void printPrep(const char* name, const PrepMetric& metric)
{
	std::cout << "prep scenario=" << name
			  << " ok=" << (metric.ok ? 1 : 0)
			  << " median_ns=" << metric.medianNs
			  << " p99_ns=" << metric.p99Ns
			  << " min_ns=" << metric.minNs
			  << " max_ns=" << metric.maxNs
			  << " peak_rss_kb=" << metric.peakRssKb
			  << " mismatch=" << metric.mismatchCount
			  << " legacy_corrupt_total=" << metric.legacyCorrupt
			  << (metric.message[0] != '\0' ? std::string(" message=") + metric.message : std::string())
			  << '\n';
}

} // namespace

int main(int argc, char** argv)
{
	Config config;
	bool runPreparation = true;
	bool runFrames = true;

	for (int index = 1; index < argc; ++index) {
		std::string argument = argv[index];
		if (argument == "--quick") {
			config.quick = true;
			config.count = 10000;
			config.rounds = 5;
			config.warmup = 1;
			config.payloadSize = 64;
			config.frames = 121;
		} else if (argument.rfind("--count=", 0) == 0) {
			config.count = static_cast<uint32_t>(std::stoul(argument.substr(8)));
		} else if (argument.rfind("--threads=", 0) == 0) {
			config.threads = static_cast<uint32_t>(std::stoul(argument.substr(10)));
		} else if (argument.rfind("--rounds=", 0) == 0) {
			config.rounds = static_cast<uint32_t>(std::stoul(argument.substr(9)));
		} else if (argument.rfind("--payload=", 0) == 0) {
			config.payloadSize = static_cast<uint32_t>(std::stoul(argument.substr(10)));
		} else if (argument.rfind("--frames=", 0) == 0) {
			config.frames = static_cast<uint32_t>(std::stoul(argument.substr(9)));
		} else if (argument == "--prep-only") {
			runFrames = false;
		} else if (argument == "--frame-only") {
			runPreparation = false;
		} else if (argument == "--help" || argument == "-h") {
			std::cout << "usage: benchmark_resource_preparation [--quick] [--count=N] "
						 "[--threads=N] [--rounds=N] [--payload=N] [--frames=N] [--prep-only|--frame-only]\n";
			return 0;
		}
	}

	std::cout << "Resource preparation benchmark: count=" << config.count
			  << " threads=" << config.threads << " rounds=" << config.rounds
			  << " payload_bytes=" << config.payloadSize
			  << " frames=" << config.frames << " profile=" << (config.quick ? "quick" : "full") << '\n';

	bool allPassed = true;

	PrepMetric safeMetric;
	PrepMetric serialMetric;
	PrepMetric legacyMetric;

	if (runPreparation) {
		safeMetric = forkMeasure([&] { return runSafePreparation(config); });
		serialMetric = forkMeasure([&] { return runSerialPreparation(config); });
		legacyMetric = forkMeasure([&] { return runLegacyPreparation(config); });

		printPrep("safe-disjoint-chunks", safeMetric);
		printPrep("serial-direct", serialMetric);
		printPrep("legacy-shared-block", legacyMetric);

		if (!safeMetric.ok || !serialMetric.ok || !legacyMetric.ok) {
			std::cerr << "benchmark scenario setup/verification failed\n";
			allPassed = false;
		}
		if (safeMetric.mismatchCount != 0) {
			std::cerr << "GATE FAIL: safe preparation has descriptor/content mismatches\n";
			allPassed = false;
		}

		const double timeRatio = safeMetric.medianNs / legacyMetric.medianNs;
		const double p99Ratio = safeMetric.p99Ns / legacyMetric.p99Ns;
		const double memoryRatio = legacyMetric.peakRssKb > 0
			? static_cast<double>(safeMetric.peakRssKb) / legacyMetric.peakRssKb
			: 0.0;
		const double serialRatio = safeMetric.medianNs / serialMetric.medianNs;

		std::cout << "GATE preparation_time_median safe/legacy ratio=" << timeRatio
				  << " limit=1.15 pass=" << (passes(timeRatio, 1.15) ? 1 : 0) << '\n';
		std::cout << "GATE preparation_time_p99 safe/legacy ratio=" << p99Ratio
				  << " limit=1.15 reported_only=" << (passes(p99Ratio, 1.15) ? 1 : 0) << '\n';
		std::cout << "GATE preparation_time_median safe/serial ratio=" << serialRatio
				  << " reference_only limit=1.15 ratio=" << serialRatio << '\n';
		std::cout << "GATE memory_peak_rss safe/legacy ratio=" << memoryRatio
				  << " limit=1.20 pass=" << (memoryRatio > 0.0 && passes(memoryRatio, 1.20) ? 1 : 0)
				  << " safe_rss_kb=" << safeMetric.peakRssKb
				  << " legacy_rss_kb=" << legacyMetric.peakRssKb << '\n';

		if (!passes(timeRatio, 1.15)) {
			allPassed = false;
		}
		if (memoryRatio == 0.0 || !passes(memoryRatio, 1.20)) {
			allPassed = false;
		}
	}

	if (runFrames) {
		FrameMetric safeFrame = runSafeFramePressure(config);
		FrameMetric legacyFrame = runLegacyFramePressure(config);
		std::cout << "FRAME safe p50_ns=" << safeFrame.p50Ns
				  << " p99_ns=" << safeFrame.p99Ns << " sink=" << safeFrame.sink
				  << (safeFrame.message[0] != '\0' ? std::string(" message=") + safeFrame.message : std::string())
				  << '\n';
		std::cout << "FRAME legacy p50_ns=" << legacyFrame.p50Ns
				  << " p99_ns=" << legacyFrame.p99Ns << " sink=" << legacyFrame.sink
				  << (legacyFrame.message[0] != '\0' ? std::string(" message=") + legacyFrame.message : std::string())
				  << '\n';

		if (!safeFrame.ok || !legacyFrame.ok) {
			allPassed = false;
		} else {
			const double frameP99Ratio = safeFrame.p99Ns / legacyFrame.p99Ns;
			std::cout << "GATE frame_p99 safe/legacy ratio=" << frameP99Ratio
					  << " limit=1.20 pass=" << (passes(frameP99Ratio, 1.20) ? 1 : 0) << '\n';
			if (!passes(frameP99Ratio, 1.20)) {
				allPassed = false;
			}
		}
	}

	std::cout << "RESOURCE_PREPARATION_BENCH: RESULT: " << (allPassed ? "PASS" : "FAIL") << '\n';
	return allPassed ? 0 : 1;
}
