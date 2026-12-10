#include "resource_test_support.h"

#include <atomic>
#include <cstdint>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_checkCount = 0;
int g_failureCount = 0;

#define RP_CHECK(condition)                                                                      \
	do {                                                                                        \
		++g_checkCount;                                                                         \
		if (!(condition)) {                                                                     \
			++g_failureCount;                                                                   \
			std::cerr << "  CHECK failed: " #condition " at " << __FILE__ << ':' << __LINE__     \
					  << '\n';                                                                 \
		}                                                                                       \
	} while (false)

#define RP_CHECK_EQ(actual, expected)                                                           \
	do {                                                                                        \
		auto rpActualValue = (actual);                                                         \
		auto rpExpectedValue = (expected);                                                     \
		++g_checkCount;                                                                         \
		if (rpActualValue != rpExpectedValue) {                                                 \
			++g_failureCount;                                                                   \
			std::cerr << "  CHECK_EQ failed: " #actual " == " #expected " ("                   \
					  << static_cast<unsigned long long>(rpActualValue) << " != "                \
					  << static_cast<unsigned long long>(rpExpectedValue) << ") at "            \
					  << __FILE__ << ':' << __LINE__ << '\n';                                  \
		}                                                                                       \
	} while (false)

void testHashAndDescriptorChecksum()
{
	const std::vector<uint8_t> firstContent = {1, 2, 3, 4, 5, 6, 7, 8};
	const std::vector<uint8_t> secondContent = {8, 7, 6, 5, 4, 3, 2, 1};

	RP_CHECK_EQ(rp::hashBytes(firstContent.data(), firstContent.size()),
		rp::hashBytes(firstContent.data(), firstContent.size()));
	RP_CHECK(rp::hashBytes(firstContent.data(), firstContent.size())
		!= rp::hashBytes(secondContent.data(), secondContent.size()));
	RP_CHECK(rp::hashBytes(firstContent.data(), firstContent.size(), 1)
		!= rp::hashBytes(firstContent.data(), firstContent.size(), 2));

	rp::ResourceSpec spec = rp_test::specForIndex(0, 128);
	auto asset = std::make_shared<rp::SourceAsset>(std::move(spec));
	rp::ResourceDescriptor descriptor{};
	rp::populateDescriptor(descriptor, asset->handle(), *asset);

	RP_CHECK(rp::verifyDescriptor(descriptor, asset->handle(), *asset));
	const uint32_t checksum = descriptor.fieldChecksum;
	RP_CHECK_EQ(descriptor.fieldChecksum, checksum);

	rp::ResourceDescriptor mutated = descriptor;
	mutated.width += 1;
	RP_CHECK(!rp::verifyDescriptor(mutated, asset->handle(), *asset));

	mutated = descriptor;
	mutated.contentHash += 1;
	RP_CHECK(!rp::verifyDescriptor(mutated, asset->handle(), *asset));

	mutated = descriptor;
	mutated.fieldChecksum ^= 0x1u;
	RP_CHECK(!rp::verifyDescriptor(mutated, asset->handle(), *asset));
}

void testEveryResourceKindAndLeaseLifetime(bool quick)
{
	(void)quick;
	for (uint32_t kindIndex = 0; kindIndex < static_cast<uint32_t>(rp::ResourceKind::KindCount); ++kindIndex) {
		const rp::ResourceKind kind = static_cast<rp::ResourceKind>(kindIndex);
		auto asset = std::make_shared<rp::SourceAsset>(rp_test::specWithKind(
			1000000ULL + kindIndex, kind, 96));
		const rp::ResourceHandle handle = asset->handle();

		rp::ResourceRegistry registry;
		registry.add(asset);
		RP_CHECK_EQ(registry.liveCount(), 1u);

		rp::PrepareOutcome outcome = rp::prepareBatchSerial({handle}, registry);
		RP_CHECK_EQ(outcome.status, rp::PrepareStatus::Ok);
		RP_CHECK(outcome.batch != nullptr);
		RP_CHECK_EQ(outcome.batch->size(), 1u);
		RP_CHECK(outcome.batch->verify({handle}));
		RP_CHECK(rp::toString(kind) != nullptr);

		RP_CHECK(registry.release(handle.id));
		RP_CHECK_EQ(registry.liveCount(), 0u);
		RP_CHECK(outcome.batch->verify({handle}));
		RP_CHECK_EQ(outcome.batch->at(0).kind, kind);
		RP_CHECK_EQ(outcome.batch->at(0).contentSize, 96u);
		RP_CHECK(outcome.batch->at(0).content[0]
			== asset->content()[0]);

		outcome.batch.reset();
		RP_CHECK(asset.use_count() == 1);
	}
}

void test100000ResourcesAt64Threads(bool quick)
{
	const uint32_t count = quick ? 10000u : rp::kRequiredResourceCount;
	const uint32_t payloadSize = 64;

	rp::ResourcePreparationSystem system(rp::kDefaultThreadCount);
	RP_CHECK_EQ(system.threadCount(), rp::kDefaultThreadCount);

	std::vector<rp::ResourceHandle> handles;
	handles.reserve(count);
	for (uint32_t index = 0; index < count; ++index) {
		rp::ResourceSpec spec = rp_test::specForIndex(index, payloadSize);
		const rp::ResourceHandle handle = spec.handle;
		handles.push_back(handle);
		system.registry().add(std::make_shared<rp::SourceAsset>(std::move(spec)));
	}
	RP_CHECK_EQ(system.registry().liveCount(), static_cast<size_t>(count));

	const uint32_t chunkSizes[] = {1u, 16u, 64u};
	std::vector<double> elapsedMs;
	for (uint32_t round = 0; round < (quick ? 1u : 3u); ++round) {
		rp::PrepareOptions options;
		options.chunkSize = chunkSizes[round % 3u];
		options.validateOnPrepare = true;

		const double start = rp_test::nowSeconds();
		rp::PrepareOutcome outcome = system.prepare(handles, rp::CancellationToken{}, options);
		const double elapsed = (rp_test::nowSeconds() - start) * 1000.0;
		elapsedMs.push_back(elapsed);

		RP_CHECK_EQ(outcome.status, rp::PrepareStatus::Ok);
		RP_CHECK(outcome.batch != nullptr);
		RP_CHECK_EQ(outcome.report.requested, count);
		RP_CHECK_EQ(outcome.report.succeeded, count);
		RP_CHECK_EQ(outcome.report.failed, 0u);
		RP_CHECK(outcome.report.failures.empty());
		RP_CHECK(outcome.batch->sealed());
		RP_CHECK(outcome.batch->verify(handles));

		uint64_t mismatches = 0;
		for (uint32_t index = 0; index < count; ++index) {
			const rp::ResourceDescriptor& descriptor = (*outcome.batch)[index];
			rp::ResourceRegistry::AcquireResult asset = system.registry().acquire(handles[index]);
			if (!asset.asset
				|| !rp::verifyDescriptor(descriptor, handles[index], *asset.asset)) {
				++mismatches;
			}
		}
		RP_CHECK_EQ(mismatches, 0ULL);
	}

	std::sort(elapsedMs.begin(), elapsedMs.end());
	const double medianMs = elapsedMs[elapsedMs.size() / 2];
	std::cout << "  stress: count=" << count << " threads=64 rounds=" << elapsedMs.size()
			  << " median_prepare_ms=" << medianMs << " mismatches=0\n";
}

void testCancellationMidPreparation(bool quick)
{
	const uint32_t count = quick ? 5000u : rp::kRequiredResourceCount;
	const uint32_t payloadSize = quick ? 64u : 256u;
	const uint64_t cancelAfterCompleted = quick ? 500ull : 5000ull;

	rp::ResourcePreparationSystem system(64);
	std::vector<rp::ResourceHandle> handles;
	handles.reserve(count);
	for (uint32_t index = 0; index < count; ++index) {
		rp::ResourceSpec spec = rp_test::specForIndex(index, payloadSize);
		handles.push_back(spec.handle);
		system.registry().add(std::make_shared<rp::SourceAsset>(std::move(spec)));
	}

	rp::CancellationSource cancellation;
	rp::PrepareOptions options;
	options.chunkSize = 8;
	options.progress = [&](uint64_t completed, uint32_t, uint32_t) {
		if (completed == cancelAfterCompleted) {
			cancellation.cancel();
		}
	};

	rp::PrepareOutcome outcome = system.prepare(handles, cancellation.token(), options);
	RP_CHECK_EQ(outcome.status, rp::PrepareStatus::Cancelled);
	RP_CHECK(outcome.batch == nullptr);
	RP_CHECK(outcome.report.succeeded < count);
	std::cout << "  cancellation: requested=" << count
			  << " succeeded=" << outcome.report.succeeded
			  << " status=" << rp::toString(outcome.status) << '\n';

	std::vector<rp::ResourceHandle> recoveryHandles(handles.begin(), handles.begin() + 32);
	rp::PrepareOutcome recovery = system.prepare(recoveryHandles);
	RP_CHECK_EQ(recovery.status, rp::PrepareStatus::Ok);
	RP_CHECK(recovery.batch != nullptr);
	RP_CHECK(recovery.batch->verify(recoveryHandles));

	rp::CancellationSource alreadyCanceled;
	alreadyCanceled.cancel();
	rp::PrepareOutcome canceledBeforeStart = system.prepare(recoveryHandles,
		alreadyCanceled.token());
	RP_CHECK_EQ(canceledBeforeStart.status, rp::PrepareStatus::Cancelled);
	RP_CHECK(canceledBeforeStart.batch == nullptr);
}

void testReleasedResourcesIdentifyKind(bool quick)
{
	(void)quick;
	for (uint32_t kindIndex = 0; kindIndex < static_cast<uint32_t>(rp::ResourceKind::KindCount); ++kindIndex) {
		const rp::ResourceKind kind = static_cast<rp::ResourceKind>(kindIndex);
		const uint32_t count = 96;
		const uint32_t targetIndex = 37;

		rp::ResourceRegistry registry;
		std::vector<rp::ResourceHandle> handles;
		handles.reserve(count);
		for (uint32_t index = 0; index < count; ++index) {
			const uint64_t id = static_cast<uint64_t>(kindIndex) * 100000ULL + index + 1;
			auto asset = std::make_shared<rp::SourceAsset>(
				rp_test::specWithKind(id, kind, 64));
			handles.push_back(asset->handle());
			registry.add(asset);
		}

		const uint64_t targetId = handles[targetIndex].id;
		std::vector<rp::ResourceHandle> staleHandles = handles;
		staleHandles[targetIndex].generation = 99;
		rp::PrepareOutcome stale = rp::prepareBatchSerial(staleHandles, registry);
		RP_CHECK_EQ(stale.status, rp::PrepareStatus::GenerationMismatch);
		const rp::PrepareFailure* staleFailure = stale.report.firstFailure();
		RP_CHECK(staleFailure != nullptr);
		if (staleFailure != nullptr) {
			RP_CHECK_EQ(staleFailure->index, targetIndex);
			RP_CHECK_EQ(static_cast<uint32_t>(staleFailure->kind), static_cast<uint32_t>(kind));
		}

		RP_CHECK(registry.release(targetId));
		RP_CHECK_EQ(registry.liveCount(), static_cast<size_t>(count - 1));

		rp::PrepareOutcome released = rp::prepareBatchSerial(handles, registry);
		RP_CHECK_EQ(released.status, rp::PrepareStatus::ResourceReleased);
		RP_CHECK(released.batch == nullptr);
		const rp::PrepareFailure* failure = released.report.firstFailure();
		RP_CHECK(failure != nullptr);
		if (failure != nullptr) {
			RP_CHECK_EQ(failure->index, targetIndex);
			RP_CHECK_EQ(static_cast<uint32_t>(failure->kind), static_cast<uint32_t>(kind));
			RP_CHECK_EQ(failure->resourceId, targetId);
			RP_CHECK(!failure->reason.empty());
		}
	}
}

void testConcurrentEarlyRelease(bool quick)
{
	const uint32_t count = quick ? 2000u : 20000u;
	const uint32_t rounds = quick ? 2u : 5u;

	rp::ResourcePreparationSystem system(64);
	for (uint32_t round = 0; round < rounds; ++round) {
		system.registry().clear();
		std::vector<rp::ResourceHandle> handles = rp_test::handlesForIndices(count);
		for (uint32_t index = 0; index < count; ++index) {
			system.registry().add(rp_test::assetForIndex(index, 64));
		}

		std::atomic<bool> stopReleaser{false};
		std::atomic<uint64_t> releasedCount{0};
		std::thread releaser([&] {
			std::mt19937_64 random(0x80370ULL + round);
			while (!stopReleaser.load(std::memory_order_acquire)) {
				const uint32_t index = static_cast<uint32_t>(random() % count);
				if (system.registry().release(handles[index].id)) {
					releasedCount.fetch_add(1, std::memory_order_relaxed);
				}
				std::this_thread::yield();
			}
		});

		rp::PrepareOptions options;
		options.chunkSize = 8;
		rp::PrepareOutcome outcome = system.prepare(handles, rp::CancellationToken{}, options);
		stopReleaser.store(true, std::memory_order_release);
		releaser.join();

		const bool validStatus = outcome.status == rp::PrepareStatus::Ok
			|| outcome.status == rp::PrepareStatus::ResourceReleased
			|| outcome.status == rp::PrepareStatus::GenerationMismatch;
		RP_CHECK(validStatus);
		if (outcome.status == rp::PrepareStatus::Ok) {
			RP_CHECK(outcome.batch != nullptr);
			RP_CHECK(outcome.batch->verify(handles));
		} else {
			const rp::PrepareFailure* failure = outcome.report.firstFailure();
			RP_CHECK(failure != nullptr);
			if (failure != nullptr) {
				RP_CHECK(failure->index < count);
				RP_CHECK(static_cast<uint32_t>(failure->kind)
					< static_cast<uint32_t>(rp::ResourceKind::KindCount));
			}
		}
		std::cout << "  concurrent-release round=" << round
				  << " status=" << rp::toString(outcome.status)
				  << " released=" << releasedCount.load() << '\n';
	}
}

void testVerificationGateHasTeeth(bool quick)
{
	(void)quick;
	const uint32_t count = 16;
	std::vector<rp::ResourceHandle> handles = rp_test::handlesForIndices(count);
	rp::ResourceRegistry registry;
	for (uint32_t index = 0; index < count; ++index) {
		registry.add(rp_test::assetForIndex(index, 64));
	}

	rp::PrepareOutcome outcome = rp::prepareBatchSerial(handles, registry);
	RP_CHECK_EQ(outcome.status, rp::PrepareStatus::Ok);

	auto& descriptor = (*outcome.batch)[0];
	descriptor.width += 17;
	std::vector<rp::PrepareFailure> failures;
	RP_CHECK(!outcome.batch->verify(handles, &failures));
	RP_CHECK_EQ(failures.size(), 1u);
	RP_CHECK_EQ(failures[0].index, 0u);
	RP_CHECK_EQ(failures[0].kind, handles[0].kind);

	std::vector<rp::ResourceHandle> wrongSize(handles.begin(), handles.begin() + 3);
	RP_CHECK(!outcome.batch->verify(wrongSize));

	bool threwOutOfRange = false;
	try {
		(void)outcome.batch->at(count + 1);
	} catch (const std::out_of_range&) {
		threwOutOfRange = true;
	}
	RP_CHECK(threwOutOfRange);
}

void testRepeatedRecycleAndFrameConsumption(bool quick)
{
	const uint32_t cycles = quick ? 100u : 500u;
	const uint32_t resourcesPerCycle = quick ? 128u : 256u;
	rp::ResourcePreparationSystem system(64);
	uint64_t frameSink = 0;

	for (uint32_t cycle = 0; cycle < cycles; ++cycle) {
		std::vector<rp::ResourceHandle> handles;
		handles.reserve(resourcesPerCycle);
		for (uint32_t index = 0; index < resourcesPerCycle; ++index) {
			const uint32_t globalIndex = cycle * resourcesPerCycle + index;
			rp::ResourceSpec spec = rp_test::specForIndex(globalIndex, 48);
			handles.push_back(spec.handle);
			system.registry().add(std::make_shared<rp::SourceAsset>(std::move(spec)));
		}

		rp::PrepareOutcome outcome = system.prepare(handles);
		RP_CHECK_EQ(outcome.status, rp::PrepareStatus::Ok);
		RP_CHECK(outcome.batch->verify(handles));

		for (uint32_t frame = 0; frame < 4; ++frame) {
			frameSink += rp_test::consumeFrame(*outcome.batch);
		}

		for (const rp::ResourceHandle& handle : handles) {
			RP_CHECK(system.registry().release(handle.id));
		}
		outcome.batch.reset();
		RP_CHECK_EQ(system.registry().liveCount(), static_cast<size_t>(0));
	}

	RP_CHECK(frameSink != 0);
	std::cout << "  recycle: cycles=" << cycles
			  << " resources_per_cycle=" << resourcesPerCycle
			  << " final_live=0 frame_sink=" << frameSink << '\n';
}

void testLargeBatchFrameP99(bool quick)
{
	const uint32_t count = quick ? 10000u : rp::kRequiredResourceCount;
	const uint32_t frames = quick ? 120u : 300u;
	rp::ResourcePreparationSystem system(64);
	std::vector<rp::ResourceHandle> handles = rp_test::handlesForIndices(count);
	for (uint32_t index = 0; index < count; ++index) {
		system.registry().add(rp_test::assetForIndex(index, 64));
	}

	rp::PrepareOutcome batch = system.prepare(handles);
	RP_CHECK_EQ(batch.status, rp::PrepareStatus::Ok);

	std::vector<double> frameNs;
	frameNs.reserve(frames);
	uint64_t sink = 0;
	for (uint32_t frame = 0; frame < frames; ++frame) {
		const double start = rp_test::nowSeconds();
		sink += rp_test::consumeFrame(*batch.batch);
		frameNs.push_back((rp_test::nowSeconds() - start) * 1.0e9);
	}

	const double p50 = rp_test::percentileNs(frameNs, 0.50);
	const double p99 = rp_test::percentileNs(frameNs, 0.99);
	std::cout << "  frame-consume: count=" << count << " frames=" << frames
			  << " p50_ns=" << p50 << " p99_ns=" << p99 << " sink=" << sink << '\n';
	RP_CHECK(p99 > 0.0);
}

int runSoak(double seconds)
{
	const uint32_t count = 1024;
	rp::ResourcePreparationSystem system(64);
	std::vector<double> windowP99;
	std::vector<double> frameSamples;
	uint64_t totalCycles = 0;
	uint64_t totalFrames = 0;
	uint64_t nextIdBase = 1;

	const auto deadline = std::chrono::steady_clock::now()
		+ std::chrono::duration_cast<std::chrono::steady_clock::duration>(
			std::chrono::duration<double>(seconds));

	while (std::chrono::steady_clock::now() < deadline) {
		std::vector<rp::ResourceHandle> handles;
		handles.reserve(count);
		for (uint32_t index = 0; index < count; ++index) {
			const uint64_t id = nextIdBase + index;
			rp::ResourceSpec spec = rp_test::specWithKind(id,
				static_cast<rp::ResourceKind>(index % static_cast<uint32_t>(rp::ResourceKind::KindCount)),
				64);
			handles.push_back(spec.handle);
			system.registry().add(std::make_shared<rp::SourceAsset>(std::move(spec)));
		}
		nextIdBase += count;

		rp::PrepareOutcome outcome = system.prepare(handles);
		if (outcome.status != rp::PrepareStatus::Ok) {
			std::cerr << "soak preparation failed: " << rp::toString(outcome.status) << '\n';
			return 1;
		}

		for (uint32_t frame = 0; frame < 16; ++frame) {
			const double start = rp_test::nowSeconds();
			(void)rp_test::consumeFrame(*outcome.batch);
			frameSamples.push_back((rp_test::nowSeconds() - start) * 1.0e9);
			++totalFrames;
			if (frameSamples.size() >= 256) {
				windowP99.push_back(rp_test::percentileNs(frameSamples, 0.99));
				frameSamples.clear();
			}
		}

		for (const rp::ResourceHandle& handle : handles) {
			system.registry().release(handle.id);
		}
		outcome.batch.reset();
		++totalCycles;
	}

	if (!frameSamples.empty()) {
		windowP99.push_back(rp_test::percentileNs(frameSamples, 0.99));
	}

	const size_t live = system.registry().liveCount();
	const double firstP99 = windowP99.empty() ? 0.0 : windowP99.front();
	const double lastP99 = windowP99.empty() ? 0.0 : windowP99.back();
	const double trendRatio = firstP99 > 0.0 ? lastP99 / firstP99 : 0.0;
	std::cout << "soak: seconds=" << seconds << " cycles=" << totalCycles
			  << " frames=" << totalFrames << " windows=" << windowP99.size()
			  << " first_p99_ns=" << firstP99 << " last_p99_ns=" << lastP99
			  << " trend_ratio=" << trendRatio << " live_resources=" << live << '\n';

	if (live != 0) {
		std::cerr << "soak leaked resources: " << live << '\n';
		return 1;
	}
	return g_failureCount == 0 ? 0 : 1;
}

using TestFunction = void (*)(bool);

void runCase(const char* name, TestFunction function, bool quick)
{
	const int before = g_failureCount;
	const double start = rp_test::nowSeconds();
	std::cout << "[test] " << name << " ... " << std::flush;
	function(quick);
	const double elapsedMs = (rp_test::nowSeconds() - start) * 1000.0;
	if (g_failureCount == before) {
		std::cout << "OK (" << elapsedMs << " ms)\n";
	} else {
		std::cout << "FAILED (" << elapsedMs << " ms)\n";
	}
}

} // namespace

int main(int argc, char** argv)
{
	bool quick = false;
	double soakSeconds = 0.0;
	for (int index = 1; index < argc; ++index) {
		const std::string argument = argv[index];
		if (argument == "--quick") {
			quick = true;
		} else if (argument == "--soak-seconds" && index + 1 < argc) {
			soakSeconds = std::stod(argv[++index]);
		} else if (argument.rfind("--soak-seconds=", 0) == 0) {
			soakSeconds = std::stod(argument.substr(std::string("--soak-seconds=").size()));
		} else if (argument == "--help" || argument == "-h") {
			std::cout << "usage: resource_preparation_tests [--quick] [--soak-seconds=N]\n";
			return 0;
		}
	}

	std::cout << "Resource preparation tests: profile=" << (quick ? "quick" : "full") << '\n';

	testHashAndDescriptorChecksum();
	runCase("every-resource-kind-and-lease-lifetime", testEveryResourceKindAndLeaseLifetime, quick);
	runCase("100000-resources-64-threads-exact", test100000ResourcesAt64Threads, quick);
	runCase("cancellation-mid-preparation", testCancellationMidPreparation, quick);
	runCase("released-resources-identify-kind", testReleasedResourcesIdentifyKind, quick);
	runCase("concurrent-early-release", testConcurrentEarlyRelease, quick);
	runCase("verification-gate-has-teeth", testVerificationGateHasTeeth, quick);
	runCase("repeated-recycle-and-frame-consumption", testRepeatedRecycleAndFrameConsumption, quick);
	runCase("large-batch-frame-p99-consumption", testLargeBatchFrameP99, quick);

	int exitCode = g_failureCount == 0 ? 0 : 1;
	if (soakSeconds > 0.0) {
		exitCode = runSoak(soakSeconds);
	}

	std::cout << "checks=" << g_checkCount << " failures=" << g_failureCount << '\n';
	std::cout << "RESOURCE_PREPARATION_TESTS: RESULT: "
			  << (g_failureCount == 0 ? "PASS" : "FAIL") << '\n';
	return exitCode;
}
