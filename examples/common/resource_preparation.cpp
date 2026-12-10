#include "resource_preparation.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <thread>
#include <utility>

namespace rp {

namespace {

void appendFailure(std::vector<PrepareFailure>& failures,
	PrepareStatus status,
	ResourceKind kind,
	uint32_t index,
	uint64_t resourceId,
	std::string reason)
{
	PrepareFailure failure;
	failure.status = status;
	failure.kind = kind;
	failure.index = index;
	failure.resourceId = resourceId;
	failure.reason = std::move(reason);
	failures.push_back(std::move(failure));
}

bool prepareOne(uint32_t index,
	const ResourceHandle& handle,
	ResourceRegistry& registry,
	ResourceBatch& batch,
	bool validateOnPrepare,
	std::vector<PrepareFailure>& failures)
{
	ResourceRegistry::AcquireResult acquired = registry.acquire(handle);
	if (acquired.status != PrepareStatus::Ok || !acquired.asset) {
		const char* reason = acquired.status == PrepareStatus::GenerationMismatch
			? "resource generation does not match the handle"
			: "resource is not live or was released before preparation";
		appendFailure(failures, acquired.status, handle.kind, index, handle.id, reason);
		return false;
	}

	batch.lease(index) = acquired.asset;
	populateDescriptor(batch[index], handle, *acquired.asset);

	if (validateOnPrepare
		&& !verifyDescriptor(batch[index], handle, *acquired.asset)) {
		appendFailure(failures,
			PrepareStatus::DescriptorMismatch,
			handle.kind,
			index,
			handle.id,
			"descriptor fields or content checksum do not match the resource");
		return false;
	}

	return true;
}

bool fillResolvedItem(uint32_t index,
	const ResourceHandle& handle,
	ResourceBatch& batch,
	bool validateOnPrepare,
	std::vector<PrepareFailure>& failures)
{
	const std::shared_ptr<SourceAsset>& asset = batch.lease(index);
	if (!asset) {
		appendFailure(failures,
			PrepareStatus::ResourceReleased,
			handle.kind,
			index,
			handle.id,
			"resource lease was not resolved before parallel preparation");
		return false;
	}

	populateDescriptor(batch[index], handle, *asset);
	if (validateOnPrepare
		&& !verifyDescriptor(batch[index], handle, *asset)) {
		appendFailure(failures,
			PrepareStatus::DescriptorMismatch,
			handle.kind,
			index,
			handle.id,
			"descriptor fields or content checksum do not match the resource");
		return false;
	}

	return true;
}

PrepareReport buildReport(uint32_t requested,
	uint32_t succeeded,
	uint32_t workerCount,
	std::chrono::nanoseconds elapsed,
	std::vector<PrepareFailure> failures,
	const CancellationToken& token,
	const ResourceBatch* batch)
{
	std::sort(failures.begin(), failures.end(),
		[](const PrepareFailure& left, const PrepareFailure& right) {
			return left.index < right.index;
		});

	PrepareReport report;
	report.requested = requested;
	report.succeeded = succeeded;
	report.failed = static_cast<uint32_t>(failures.size());
	report.workerCount = workerCount;
	report.elapsed = elapsed;
	report.failures = std::move(failures);

	if (batch != nullptr) {
		report.descriptorBytes = static_cast<uint64_t>(batch->size()) * sizeof(ResourceDescriptor);
		report.leaseBytes = static_cast<uint64_t>(batch->size()) * sizeof(std::shared_ptr<SourceAsset>);
		for (uint32_t index = 0; index < batch->size(); ++index) {
			const std::shared_ptr<SourceAsset>& asset = batch->lease(index);
			if (asset) {
				report.contentBytes += asset->contentSize();
			}
		}
	}

	if (succeeded == requested && report.failed == 0) {
		report.status = PrepareStatus::Ok;
	} else if (token.isCanceled()) {
		report.status = PrepareStatus::Cancelled;
	} else if (!report.failures.empty()) {
		report.status = report.failures.front().status;
	} else {
		report.status = PrepareStatus::InternalError;
	}

	return report;
}

} // namespace

const char* toString(ResourceKind kind)
{
	switch (kind) {
	case ResourceKind::Texture2D: return "texture-2d";
	case ResourceKind::Texture3D: return "texture-3d";
	case ResourceKind::TextureCube: return "texture-cube";
	case ResourceKind::VertexBuffer: return "vertex-buffer";
	case ResourceKind::IndexBuffer: return "index-buffer";
	case ResourceKind::ShaderProgram: return "shader-program";
	case ResourceKind::UniformBuffer: return "uniform-buffer";
	case ResourceKind::FrameBuffer: return "frame-buffer";
	case ResourceKind::KindCount: break;
	}
	return "unknown-resource";
}

const char* toString(PrepareStatus status)
{
	switch (status) {
	case PrepareStatus::Ok: return "ok";
	case PrepareStatus::Cancelled: return "cancelled";
	case PrepareStatus::InvalidArgument: return "invalid-argument";
	case PrepareStatus::ResourceReleased: return "resource-released";
	case PrepareStatus::GenerationMismatch: return "generation-mismatch";
	case PrepareStatus::DescriptorMismatch: return "descriptor-mismatch";
	case PrepareStatus::InternalError: return "internal-error";
	}
	return "unknown";
}

SourceAsset::SourceAsset(ResourceSpec spec)
	: m_spec(std::move(spec))
{
}

void ResourceRegistry::add(std::shared_ptr<SourceAsset> asset)
{
	if (!asset) {
		return;
	}
	std::lock_guard<std::mutex> lock(m_mutex);
	m_assets.emplace(asset->id(), std::move(asset));
}

ResourceRegistry::AcquireResult ResourceRegistry::acquire(const ResourceHandle& handle) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	auto found = m_assets.find(handle.id);
	if (found == m_assets.end()) {
		return AcquireResult{nullptr, PrepareStatus::ResourceReleased};
	}
	if (found->second->generation() != handle.generation) {
		return AcquireResult{nullptr, PrepareStatus::GenerationMismatch};
	}
	return AcquireResult{found->second, PrepareStatus::Ok};
}

bool ResourceRegistry::release(uint64_t id)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_assets.erase(id) > 0;
}

void ResourceRegistry::clear()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_assets.clear();
}

size_t ResourceRegistry::liveCount() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_assets.size();
}

uint64_t hashBytes(const void* data, size_t size, uint64_t seed) noexcept
{
	const uint8_t* bytes = static_cast<const uint8_t*>(data);
	uint64_t hash = seed;
	for (size_t index = 0; index < size; ++index) {
		hash ^= static_cast<uint64_t>(bytes[index]);
		hash *= 0x100000001b3ULL;
	}
	return hash;
}

uint64_t mix64(uint64_t value) noexcept
{
	value += 0x9e3779b97f4a7c15ULL;
	value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
	value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
	return value ^ (value >> 31);
}

uint32_t descriptorFieldChecksum(const ResourceDescriptor& descriptor) noexcept
{
	uint64_t hash = 0x8037020261211ULL;
	auto mixField = [&](uint64_t value) {
		hash = mix64(hash ^ value);
	};

	mixField(descriptor.resourceId);
	mixField(descriptor.contentHash);
	mixField(descriptor.contentSize);
	mixField(descriptor.generation);
	mixField(descriptor.width);
	mixField(descriptor.height);
	mixField(descriptor.depth);
	mixField(descriptor.format);
	mixField(descriptor.flags);
	mixField(descriptor.descriptorVersion);
	mixField(static_cast<uint64_t>(descriptor.kind));
	return static_cast<uint32_t>(hash ^ (hash >> 32));
}

void populateDescriptor(ResourceDescriptor& descriptor,
	const ResourceHandle& handle,
	const SourceAsset& asset) noexcept
{
	std::memset(&descriptor, 0, sizeof(descriptor));
	descriptor.resourceId = handle.id;
	descriptor.kind = handle.kind;
	descriptor.generation = static_cast<uint32_t>(handle.generation);
	descriptor.content = asset.content().data();
	descriptor.contentSize = static_cast<uint32_t>(asset.contentSize());
	descriptor.width = asset.width();
	descriptor.height = asset.height();
	descriptor.depth = asset.depth();
	descriptor.format = asset.format();
	descriptor.flags = asset.flags();
	descriptor.descriptorVersion = kDescriptorVersion;
	descriptor.contentHash = hashBytes(descriptor.content, descriptor.contentSize);
	descriptor.fieldChecksum = descriptorFieldChecksum(descriptor);
}

bool verifyDescriptor(const ResourceDescriptor& descriptor,
	const ResourceHandle& handle,
	const SourceAsset& asset) noexcept
{
	if (descriptor.descriptorVersion != kDescriptorVersion
		|| descriptor.resourceId != handle.id
		|| descriptor.kind != handle.kind
		|| descriptor.generation != static_cast<uint32_t>(handle.generation)
		|| descriptor.width != asset.width()
		|| descriptor.height != asset.height()
		|| descriptor.depth != asset.depth()
		|| descriptor.format != asset.format()
		|| descriptor.flags != asset.flags()
		|| descriptor.contentSize != asset.contentSize()
		|| descriptor.content != asset.content().data()) {
		return false;
	}

	if (descriptor.contentHash != hashBytes(descriptor.content, descriptor.contentSize)) {
		return false;
	}

	return descriptor.fieldChecksum == descriptorFieldChecksum(descriptor);
}

std::vector<uint8_t> makeDeterministicContent(uint64_t resourceId,
	ResourceKind kind,
	uint32_t size,
	uint64_t seed)
{
	std::vector<uint8_t> content(size);
	uint64_t state = seed
		^ (resourceId * 0x9e3779b97f4a7c15ULL)
		^ (static_cast<uint64_t>(kind) * 0xbf58476d1ce4e5b9ULL);

	for (uint32_t offset = 0; offset < size; ++offset) {
		if ((offset & 7u) == 0) {
			state = mix64(state + static_cast<uint64_t>(offset) + resourceId);
		}
		content[offset] = static_cast<uint8_t>(state >> ((offset & 7u) * 8));
	}

	return content;
}

ResourceSpec makeDeterministicSpec(uint32_t index, uint32_t payloadSize, uint64_t seed)
{
	const ResourceKind kind = static_cast<ResourceKind>(index % static_cast<uint32_t>(ResourceKind::KindCount));
	const uint64_t id = static_cast<uint64_t>(index) + 1;

	ResourceSpec spec;
	spec.handle = ResourceHandle{id, kind, 1};
	spec.format = 0x1000u + (index % 256u);
	spec.flags = (index * 0x9e3779b1u) & 0xffffu;
	spec.content = makeDeterministicContent(id, kind, payloadSize, seed);

	switch (kind) {
	case ResourceKind::Texture2D:
		spec.width = 64u + (index % 192u);
		spec.height = 64u + (index % 128u);
		spec.depth = 1;
		break;
	case ResourceKind::Texture3D:
		spec.width = 32u + (index % 96u);
		spec.height = 32u + (index % 96u);
		spec.depth = 2u + (index % 8u);
		break;
	case ResourceKind::TextureCube:
		spec.width = 32u + (index % 64u);
		spec.height = spec.width;
		spec.depth = 6;
		break;
	case ResourceKind::VertexBuffer:
		spec.width = 32;
		spec.height = 1u + (payloadSize / 32u);
		spec.depth = 1;
		break;
	case ResourceKind::IndexBuffer:
		spec.width = (index % 2u == 0) ? 2u : 4u;
		spec.height = 1u + (payloadSize / spec.width);
		spec.depth = 1;
		break;
	case ResourceKind::ShaderProgram:
		spec.width = 0;
		spec.height = static_cast<uint32_t>(kind);
		spec.depth = index % 4u;
		break;
	case ResourceKind::UniformBuffer:
		spec.width = payloadSize;
		spec.height = 1;
		spec.depth = 1;
		break;
	case ResourceKind::FrameBuffer:
		spec.width = 128u + (index % 512u);
		spec.height = 128u + (index % 256u);
		spec.depth = 1u + (index % 4u);
		break;
	case ResourceKind::KindCount:
		break;
	}

	return spec;
}

ResourceBatch::ResourceBatch(uint32_t count)
	: m_descriptors(count)
	, m_leases(count)
{
}

ResourceBatch::ResourceBatch(ResourceBatch&&) noexcept = default;
ResourceBatch& ResourceBatch::operator=(ResourceBatch&&) noexcept = default;
ResourceBatch::~ResourceBatch() = default;

bool ResourceBatch::verify(const std::vector<ResourceHandle>& handles,
	std::vector<PrepareFailure>* failures) const
{
	std::vector<PrepareFailure> localFailures;
	std::vector<PrepareFailure>& output = failures != nullptr ? *failures : localFailures;

	if (handles.size() != m_descriptors.size()) {
		appendFailure(output,
			PrepareStatus::DescriptorMismatch,
			ResourceKind::Texture2D,
			0,
			0,
			"batch size does not match the handle list");
		return false;
	}

	for (uint32_t index = 0; index < size(); ++index) {
		const ResourceDescriptor& descriptor = m_descriptors[index];
		const std::shared_ptr<SourceAsset>& asset = m_leases[index];
		if (!asset) {
			appendFailure(output,
				PrepareStatus::ResourceReleased,
				handles[index].kind,
				index,
				handles[index].id,
				"batch does not retain the source resource lease");
			continue;
		}
		if (!verifyDescriptor(descriptor, handles[index], *asset)) {
			appendFailure(output,
				PrepareStatus::DescriptorMismatch,
				handles[index].kind,
				index,
				handles[index].id,
				"stored descriptor differs from the item resource");
		}
	}

	return output.empty();
}

uint64_t ResourceBatch::trackedBytes() const
{
	uint64_t bytes = static_cast<uint64_t>(m_descriptors.capacity()) * sizeof(ResourceDescriptor)
		+ static_cast<uint64_t>(m_leases.capacity()) * sizeof(std::shared_ptr<SourceAsset>);
	for (const std::shared_ptr<SourceAsset>& asset : m_leases) {
		if (asset) {
			bytes += asset->contentSize();
		}
	}
	return bytes;
}

PrepareOutcome prepareBatchSerial(const std::vector<ResourceHandle>& handles,
	ResourceRegistry& registry,
	const CancellationToken& token,
	const PrepareOptions& options)
{
	PrepareOutcome outcome;
	const uint32_t count = static_cast<uint32_t>(handles.size());
	outcome.report.requested = count;
	outcome.report.workerCount = 1;

	auto batch = std::make_shared<ResourceBatch>(count);
	std::vector<PrepareFailure> failures;
	uint32_t succeeded = 0;

	const auto start = std::chrono::steady_clock::now();
	for (uint32_t index = 0; index < count; ++index) {
		if (token.isCanceled()) {
			break;
		}
		if (prepareOne(index, handles[index], registry, *batch, options.validateOnPrepare, failures)) {
			++succeeded;
		}
		if (options.progress) {
			options.progress(static_cast<uint64_t>(index + 1), count, 0);
		}
	}
	const auto finish = std::chrono::steady_clock::now();

	outcome.report = buildReport(count,
		succeeded,
		1,
		std::chrono::duration_cast<std::chrono::nanoseconds>(finish - start),
		std::move(failures),
		token,
		batch.get());
	outcome.status = outcome.report.status;

	if (outcome.report.status == PrepareStatus::Ok) {
		batch->seal();
		outcome.batch = std::move(batch);
	}

	return outcome;
}

class ResourcePreparationSystem::WorkerPool {
	struct Job {
		uint32_t count = 0;
		uint32_t chunkSize = 1;
		const std::function<void(uint32_t, uint32_t, uint32_t)>* work = nullptr;
		const CancellationToken* token = nullptr;
		std::atomic<uint32_t> nextChunk{0};
		std::atomic<uint32_t> finished{0};
		std::mutex doneMutex;
		std::condition_variable doneCv;
	};

public:
	explicit WorkerPool(uint32_t threadCount)
		: m_workerCount(std::max(1u, threadCount))
	{
		m_workers.reserve(m_workerCount);
		for (uint32_t workerId = 0; workerId < m_workerCount; ++workerId) {
			m_workers.emplace_back([this, workerId] { workerLoop(workerId); });
		}
	}

	~WorkerPool()
	{
		{
			std::lock_guard<std::mutex> lock(m_wakeMutex);
			m_stopping = true;
			m_activeJob = nullptr;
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

	void runParallel(uint32_t count,
		uint32_t chunkSize,
		std::function<void(uint32_t, uint32_t, uint32_t)> work,
		const CancellationToken& token)
	{
		if (count == 0) {
			return;
		}

		Job job;
		job.count = count;
		job.chunkSize = std::max(1u, std::min(chunkSize, count));
		job.work = &work;
		job.token = &token;

		{
			std::lock_guard<std::mutex> lock(m_wakeMutex);
			m_activeJob = &job;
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
			m_activeJob = nullptr;
		}
	}

private:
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
				job = m_activeJob;
			}

			while (!job->token->isCanceled()) {
				const uint32_t begin = job->nextChunk.fetch_add(job->chunkSize,
					std::memory_order_relaxed);
				if (begin >= job->count) {
					break;
				}
				const uint32_t end = std::min(job->count, begin + job->chunkSize);
				(*job->work)(begin, end, workerId);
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
	Job* m_activeJob = nullptr;
	uint64_t m_generation = 0;
	bool m_stopping = false;
};

ResourcePreparationSystem::ResourcePreparationSystem(uint32_t threadCount)
	: m_pool(std::make_unique<WorkerPool>(threadCount))
	, m_threadCount(std::max(1u, threadCount))
{
}

ResourcePreparationSystem::~ResourcePreparationSystem() = default;

PrepareOutcome ResourcePreparationSystem::prepare(const std::vector<ResourceHandle>& handles,
	const CancellationToken& token,
	const PrepareOptions& options)
{
	PrepareOutcome outcome;
	const uint32_t count = static_cast<uint32_t>(handles.size());
	outcome.report.requested = count;
	outcome.report.workerCount = m_pool->size();

	auto batch = std::make_shared<ResourceBatch>(count);
	const auto start = std::chrono::steady_clock::now();

	std::vector<PrepareFailure> resolveFailures;
	bool resolveCancelled = false;
	for (uint32_t index = 0; index < count; ++index) {
		if (token.isCanceled()) {
			resolveCancelled = true;
			break;
		}
		ResourceRegistry::AcquireResult acquired = m_registry.acquire(handles[index]);
		if (acquired.status != PrepareStatus::Ok || !acquired.asset) {
			const char* reason = acquired.status == PrepareStatus::GenerationMismatch
				? "resource generation does not match the handle"
				: "resource is not live or was released before preparation";
			appendFailure(resolveFailures,
				acquired.status,
				handles[index].kind,
				index,
				handles[index].id,
				reason);
			continue;
		}
		batch->lease(index) = std::move(acquired.asset);
	}

	if (resolveCancelled || !resolveFailures.empty()) {
		const auto finish = std::chrono::steady_clock::now();
		const uint32_t resolvedCount = count - static_cast<uint32_t>(resolveFailures.size());
		outcome.report = buildReport(count,
			resolveCancelled ? 0u : resolvedCount,
			m_pool->size(),
			std::chrono::duration_cast<std::chrono::nanoseconds>(finish - start),
			std::move(resolveFailures),
			token,
			batch.get());
		outcome.status = outcome.report.status;
		return outcome;
	}

	std::vector<std::vector<PrepareFailure>> workerFailures(m_pool->size());
	std::atomic<uint32_t> succeeded{0};
	std::atomic<uint64_t> completed{0};

	m_pool->runParallel(count,
		options.chunkSize,
		[count, &handles, &token, &options, &batch, &workerFailures, &succeeded, &completed](
			uint32_t begin, uint32_t end, uint32_t workerId) {
			std::vector<PrepareFailure>& failures = workerFailures[workerId];
			for (uint32_t index = begin; index < end; ++index) {
				if (token.isCanceled()) {
					break;
				}
				if (fillResolvedItem(index,
						handles[index],
						*batch,
						options.validateOnPrepare,
						failures)) {
					succeeded.fetch_add(1, std::memory_order_relaxed);
				}
				const uint64_t done = completed.fetch_add(1, std::memory_order_relaxed) + 1;
				if (options.progress) {
					options.progress(done, count, workerId);
				}
			}
		},
		token);
	const auto finish = std::chrono::steady_clock::now();

	std::vector<PrepareFailure> failures;
	failures.insert(failures.end(),
		std::make_move_iterator(resolveFailures.begin()),
		std::make_move_iterator(resolveFailures.end()));
	for (std::vector<PrepareFailure>& workerFailure : workerFailures) {
		failures.insert(failures.end(),
			std::make_move_iterator(workerFailure.begin()),
			std::make_move_iterator(workerFailure.end()));
	}

	outcome.report = buildReport(count,
		succeeded.load(std::memory_order_acquire),
		m_pool->size(),
		std::chrono::duration_cast<std::chrono::nanoseconds>(finish - start),
		std::move(failures),
		token,
		batch.get());
	outcome.status = outcome.report.status;

	if (outcome.report.status == PrepareStatus::Ok) {
		batch->seal();
		outcome.batch = std::move(batch);
	}

	return outcome;
}

} // namespace rp
