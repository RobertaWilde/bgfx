#pragma once

#include "resource_preparation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <condition_variable>
#include <vector>
#include <functional>
#include <mutex>
#include <thread>

namespace rp_test {

inline constexpr uint64_t kTestSeed = 0x8037020261211ULL;

inline rp::ResourceSpec specForIndex(uint32_t index, uint32_t payloadSize = 64)
{
	return rp::makeDeterministicSpec(index, payloadSize, kTestSeed);
}

inline std::shared_ptr<rp::SourceAsset> assetForIndex(uint32_t index, uint32_t payloadSize = 64)
{
	return std::make_shared<rp::SourceAsset>(specForIndex(index, payloadSize));
}

inline rp::ResourceSpec specWithKind(uint64_t id, rp::ResourceKind kind, uint32_t payloadSize = 64)
{
	rp::ResourceSpec spec;
	spec.handle = rp::ResourceHandle{id, kind, 1};
	spec.width = 64;
	spec.height = 64;
	spec.depth = 1;
	spec.format = static_cast<uint32_t>(kind) + 0x1000u;
	spec.flags = static_cast<uint32_t>(id & 0xffffu);
	spec.content = rp::makeDeterministicContent(id, kind, payloadSize, kTestSeed);
	return spec;
}

inline std::vector<rp::ResourceHandle> handlesForIndices(uint32_t count)
{
	std::vector<rp::ResourceHandle> handles;
	handles.reserve(count);
	for (uint32_t index = 0; index < count; ++index) {
		handles.push_back(specForIndex(index).handle);
	}
	return handles;
}

inline double nowSeconds()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline double percentileNs(const std::vector<double>& values, double percentile)
{
	if (values.empty()) {
		return 0.0;
	}
	std::vector<double> sorted = values;
	std::sort(sorted.begin(), sorted.end());
	const double position = percentile * static_cast<double>(values.size() - 1);
	const size_t lower = static_cast<size_t>(std::floor(position));
	const size_t upper = std::min(values.size() - 1, lower + 1);
	const double fraction = position - static_cast<double>(lower);
	return sorted[lower] * (1.0 - fraction) + sorted[upper] * fraction;
}

inline uint64_t consumeFrame(const rp::ResourceBatch& batch)
{
	uint64_t sink = 0;
	for (uint32_t index = 0; index < batch.size(); ++index) {
		const rp::ResourceDescriptor& descriptor = batch[index];
		uint64_t mixed = rp::mix64(descriptor.resourceId
			^ descriptor.contentHash
			^ static_cast<uint64_t>(descriptor.fieldChecksum)
			^ static_cast<uint64_t>(descriptor.contentSize)
			^ static_cast<uint64_t>(descriptor.kind));
		sink = rp::mix64(sink + mixed);
		if (descriptor.content != nullptr && descriptor.contentSize != 0) {
			sink ^= static_cast<uint64_t>(descriptor.content[0]) << 8;
			sink ^= static_cast<uint64_t>(descriptor.content[descriptor.contentSize - 1]);
		}
	}
	return sink;
}

class ParallelRunner {
public:
	explicit ParallelRunner(uint32_t workerCount)
		: m_workerCount(std::max(1u, workerCount))
	{
		m_workers.reserve(m_workerCount);
		for (uint32_t workerId = 0; workerId < m_workerCount; ++workerId) {
			m_workers.emplace_back([this, workerId] { workerLoop(workerId); });
		}
	}

	~ParallelRunner()
	{
		{
			std::lock_guard<std::mutex> lock(m_wakeMutex);
			m_stopping = true;
			m_job = nullptr;
			++m_generation;
		}
		m_wakeCv.notify_all();
		for (std::thread& worker : m_workers) {
			if (worker.joinable()) {
				worker.join();
			}
		}
	}

	uint32_t size() const noexcept { return m_workerCount; }

	template <typename WorkFunction>
	void run(uint32_t count,
		uint32_t chunkSize,
		WorkFunction&& work,
		const rp::CancellationToken& token = rp::CancellationToken{})
	{
		if (count == 0) {
			return;
		}

		Job job;
		job.count = count;
		job.chunkSize = std::max(1u, std::min(chunkSize, count));
		job.token = &token;
		job.work = [&work](uint32_t begin, uint32_t end, uint32_t workerId) {
			work(begin, end, workerId);
		};

		{
			std::lock_guard<std::mutex> lock(m_wakeMutex);
			m_job = &job;
			++m_generation;
		}
		m_wakeCv.notify_all();

		{
			std::unique_lock<std::mutex> doneLock(job.doneMutex);
			job.doneCv.wait(doneLock, [&] {
				return job.finished.load(std::memory_order_acquire) == m_workerCount;
			});
		}

		{
			std::lock_guard<std::mutex> lock(m_wakeMutex);
			m_job = nullptr;
		}
	}

private:
	struct Job {
		uint32_t count = 0;
		uint32_t chunkSize = 1;
		std::function<void(uint32_t, uint32_t, uint32_t)> work;
		const rp::CancellationToken* token = nullptr;
		std::atomic<uint32_t> nextChunk{0};
		std::atomic<uint32_t> finished{0};
		std::mutex doneMutex;
		std::condition_variable doneCv;
	};

	void workerLoop(uint32_t workerId)
	{
		uint64_t seenGeneration = 0;
		for (;;) {
			Job* job = nullptr;
			{
				std::unique_lock<std::mutex> lock(m_wakeMutex);
				m_wakeCv.wait(lock, [&] {
					return m_stopping || m_generation != seenGeneration;
				});
				if (m_stopping) {
					return;
				}
				seenGeneration = m_generation;
				job = m_job;
			}

			while (!job->token->isCanceled()) {
				const uint32_t begin = job->nextChunk.fetch_add(job->chunkSize,
					std::memory_order_relaxed);
				if (begin >= job->count) {
					break;
				}
				const uint32_t end = std::min(job->count, begin + job->chunkSize);
				job->work(begin, end, workerId);
			}

			const uint32_t finished = job->finished.fetch_add(1,
				std::memory_order_acq_rel) + 1;
			if (finished == m_workerCount) {
				std::lock_guard<std::mutex> doneLock(job->doneMutex);
				job->doneCv.notify_all();
			}
		}
	}

	uint32_t m_workerCount;
	std::vector<std::thread> m_workers;
	std::mutex m_wakeMutex;
	std::condition_variable m_wakeCv;
	Job* m_job = nullptr;
	uint64_t m_generation = 0;
	bool m_stopping = false;
};

} // namespace rp_test
