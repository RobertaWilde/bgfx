#include "resource_test_support.h"

#include <atomic>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

struct RaceConfig {
	uint32_t count = 5000;
	uint32_t threads = rp::kDefaultThreadCount;
	uint32_t rounds = 20;
};

} // namespace

int main(int argc, char** argv)
{
	RaceConfig config;
	for (int index = 1; index < argc; ++index) {
		const std::string argument = argv[index];
		if (argument.rfind("--count=", 0) == 0) {
			config.count = static_cast<uint32_t>(std::stoul(argument.substr(8)));
		} else if (argument.rfind("--threads=", 0) == 0) {
			config.threads = static_cast<uint32_t>(std::stoul(argument.substr(10)));
		} else if (argument.rfind("--rounds=", 0) == 0) {
			config.rounds = static_cast<uint32_t>(std::stoul(argument.substr(9)));
		}
	}

	std::vector<rp::ResourceHandle> handles;
	std::vector<std::shared_ptr<rp::SourceAsset>> assets;
	handles.reserve(config.count);
	assets.reserve(config.count);
	for (uint32_t index = 0; index < config.count; ++index) {
		rp::ResourceSpec spec = rp_test::specForIndex(index, 64);
		handles.push_back(spec.handle);
		assets.push_back(std::make_shared<rp::SourceAsset>(std::move(spec)));
	}

	uint64_t totalCorrupt = 0;
	for (uint32_t round = 0; round < config.rounds; ++round) {
		rp::ResourceDescriptor sharedBlock{};
		std::vector<rp::ResourceDescriptor> output(config.count);
		std::atomic<uint32_t> nextIndex{0};
		std::vector<std::thread> workers;
		workers.reserve(config.threads);

		for (uint32_t worker = 0; worker < config.threads; ++worker) {
			workers.emplace_back([&] {
				while (true) {
					const uint32_t index = nextIndex.fetch_add(1, std::memory_order_relaxed);
					if (index >= config.count) {
						break;
					}

					rp::populateDescriptor(sharedBlock, handles[index], *assets[index]);
					std::this_thread::yield();
					output[index] = sharedBlock;
				}
			});
		}
		for (std::thread& worker : workers) {
			worker.join();
		}

		uint64_t corrupt = 0;
		for (uint32_t index = 0; index < config.count; ++index) {
			if (!rp::verifyDescriptor(output[index], handles[index], *assets[index])) {
				++corrupt;
			}
		}
		totalCorrupt += corrupt;
		std::cout << "race-repro round=" << round << " corrupt_descriptors=" << corrupt << '\n';
	}

	std::cout << "LEGACY_SHARED_WRITE_REPRO: count=" << config.count
			  << " threads=" << config.threads << " rounds=" << config.rounds
			  << " corrupted_total=" << totalCorrupt << '\n';
	if (totalCorrupt == 0) {
		std::cerr << "race window was not observed; rerun under ThreadSanitizer\n";
		return 2;
	}
	std::cout << "LEGACY_SHARED_WRITE_REPRO: DETECTED_TORN_DESCRIPTORS\n";
	return 0;
}
