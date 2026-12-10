#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace rp {

constexpr uint32_t kDefaultThreadCount = 64;
constexpr uint32_t kRequiredResourceCount = 100000;
constexpr uint32_t kDescriptorVersion = 1;

enum class ResourceKind : uint8_t {
	Texture2D = 0,
	Texture3D = 1,
	TextureCube = 2,
	VertexBuffer = 3,
	IndexBuffer = 4,
	ShaderProgram = 5,
	UniformBuffer = 6,
	FrameBuffer = 7,
	KindCount = 8,
};

enum class PrepareStatus : uint8_t {
	Ok = 0,
	Cancelled = 1,
	InvalidArgument = 2,
	ResourceReleased = 3,
	GenerationMismatch = 4,
	DescriptorMismatch = 5,
	InternalError = 6,
};

struct ResourceHandle {
	uint64_t id = 0;
	ResourceKind kind = ResourceKind::Texture2D;
	uint64_t generation = 1;
};

struct ResourceSpec {
	ResourceHandle handle;
	uint32_t width = 1;
	uint32_t height = 1;
	uint32_t depth = 1;
	uint32_t format = 0;
	uint32_t flags = 0;
	std::vector<uint8_t> content;
};

class SourceAsset {
public:
	explicit SourceAsset(ResourceSpec spec);

	const ResourceHandle& handle() const noexcept { return m_spec.handle; }
	ResourceKind kind() const noexcept { return m_spec.handle.kind; }
	uint64_t id() const noexcept { return m_spec.handle.id; }
	uint64_t generation() const noexcept { return m_spec.handle.generation; }
	uint32_t width() const noexcept { return m_spec.width; }
	uint32_t height() const noexcept { return m_spec.height; }
	uint32_t depth() const noexcept { return m_spec.depth; }
	uint32_t format() const noexcept { return m_spec.format; }
	uint32_t flags() const noexcept { return m_spec.flags; }
	const std::vector<uint8_t>& content() const noexcept { return m_spec.content; }
	size_t contentSize() const noexcept { return m_spec.content.size(); }

private:
	ResourceSpec m_spec;
};

class ResourceRegistry {
public:
	struct AcquireResult {
		std::shared_ptr<SourceAsset> asset;
		PrepareStatus status = PrepareStatus::Ok;
	};

	void add(std::shared_ptr<SourceAsset> asset);
	AcquireResult acquire(const ResourceHandle& handle) const;
	bool release(uint64_t id);
	void clear();
	size_t liveCount() const;

private:
	mutable std::mutex m_mutex;
	std::unordered_map<uint64_t, std::shared_ptr<SourceAsset>> m_assets;
};

class CancellationToken {
public:
	CancellationToken() = default;
	explicit CancellationToken(std::shared_ptr<std::atomic<bool>> state)
		: m_state(std::move(state))
	{
	}

	bool isCanceled() const noexcept
	{
		return m_state != nullptr && m_state->load(std::memory_order_acquire);
	}

private:
	std::shared_ptr<std::atomic<bool>> m_state;
};

class CancellationSource {
public:
	CancellationSource()
		: m_state(std::make_shared<std::atomic<bool>>(false))
	{
	}

	CancellationToken token() const { return CancellationToken(m_state); }
	void cancel() noexcept { m_state->store(true, std::memory_order_release); }
	bool isCanceled() const noexcept { return m_state->load(std::memory_order_acquire); }

private:
	std::shared_ptr<std::atomic<bool>> m_state;
};

struct ResourceDescriptor {
	uint64_t resourceId;
	uint64_t contentHash;
	const uint8_t* content;
	uint32_t contentSize;
	uint32_t generation;
	uint32_t width;
	uint32_t height;
	uint32_t depth;
	uint32_t format;
	uint32_t flags;
	uint32_t descriptorVersion;
	uint32_t fieldChecksum;
	ResourceKind kind;
	uint8_t reserved[7];
};

struct PrepareFailure {
	PrepareStatus status = PrepareStatus::InternalError;
	ResourceKind kind = ResourceKind::Texture2D;
	uint32_t index = 0;
	uint64_t resourceId = 0;
	std::string reason;
};

using ProgressCallback = std::function<void(uint64_t completed, uint32_t total, uint32_t workerId)>;

struct PrepareOptions {
	uint32_t chunkSize = 16;
	bool validateOnPrepare = true;
	ProgressCallback progress;
};

struct PrepareReport {
	PrepareStatus status = PrepareStatus::Ok;
	uint32_t requested = 0;
	uint32_t succeeded = 0;
	uint32_t failed = 0;
	uint32_t workerCount = 0;
	std::chrono::nanoseconds elapsed{0};
	uint64_t descriptorBytes = 0;
	uint64_t leaseBytes = 0;
	uint64_t contentBytes = 0;
	std::vector<PrepareFailure> failures;

	const PrepareFailure* firstFailure() const
	{
		return failures.empty() ? nullptr : &failures.front();
	}
};

class ResourceBatch {
public:
	explicit ResourceBatch(uint32_t count = 0);
	ResourceBatch(ResourceBatch&&) noexcept;
	ResourceBatch& operator=(ResourceBatch&&) noexcept;
	~ResourceBatch();

	uint32_t size() const noexcept { return static_cast<uint32_t>(m_descriptors.size()); }
	ResourceDescriptor& operator[](uint32_t index) { return m_descriptors[index]; }
	const ResourceDescriptor& operator[](uint32_t index) const { return m_descriptors[index]; }
	ResourceDescriptor& at(uint32_t index) { return m_descriptors.at(index); }
	const ResourceDescriptor& at(uint32_t index) const { return m_descriptors.at(index); }

	std::shared_ptr<SourceAsset>& lease(uint32_t index) { return m_leases[index]; }
	const std::shared_ptr<SourceAsset>& lease(uint32_t index) const { return m_leases[index]; }

	void seal() noexcept { m_sealed = true; }
	bool sealed() const noexcept { return m_sealed; }

	bool verify(const std::vector<ResourceHandle>& handles,
		std::vector<PrepareFailure>* failures = nullptr) const;
	uint64_t trackedBytes() const;

private:
	std::vector<ResourceDescriptor> m_descriptors;
	std::vector<std::shared_ptr<SourceAsset>> m_leases;
	bool m_sealed = false;
};

struct PrepareOutcome {
	PrepareStatus status = PrepareStatus::Ok;
	PrepareReport report;
	std::shared_ptr<ResourceBatch> batch;
};

PrepareOutcome prepareBatchSerial(const std::vector<ResourceHandle>& handles,
	ResourceRegistry& registry,
	const CancellationToken& token = CancellationToken{},
	const PrepareOptions& options = PrepareOptions{});

class ResourcePreparationSystem {
public:
	explicit ResourcePreparationSystem(uint32_t threadCount = kDefaultThreadCount);
	~ResourcePreparationSystem();
	ResourcePreparationSystem(const ResourcePreparationSystem&) = delete;
	ResourcePreparationSystem& operator=(const ResourcePreparationSystem&) = delete;

	uint32_t threadCount() const noexcept { return m_threadCount; }
	ResourceRegistry& registry() noexcept { return m_registry; }
	const ResourceRegistry& registry() const noexcept { return m_registry; }

	PrepareOutcome prepare(const std::vector<ResourceHandle>& handles,
		const CancellationToken& token = CancellationToken{},
		const PrepareOptions& options = PrepareOptions{});

private:
	class WorkerPool;
	std::unique_ptr<WorkerPool> m_pool;
	ResourceRegistry m_registry;
	uint32_t m_threadCount;
};

const char* toString(ResourceKind kind);
const char* toString(PrepareStatus status);

uint64_t hashBytes(const void* data, size_t size, uint64_t seed = 0xcbf29ce484222325ULL) noexcept;
uint64_t mix64(uint64_t value) noexcept;
uint32_t descriptorFieldChecksum(const ResourceDescriptor& descriptor) noexcept;
void populateDescriptor(ResourceDescriptor& descriptor,
	const ResourceHandle& handle,
	const SourceAsset& asset) noexcept;
bool verifyDescriptor(const ResourceDescriptor& descriptor,
	const ResourceHandle& handle,
	const SourceAsset& asset) noexcept;

std::vector<uint8_t> makeDeterministicContent(uint64_t resourceId,
	ResourceKind kind,
	uint32_t size,
	uint64_t seed = 0x8037020261211ULL);
ResourceSpec makeDeterministicSpec(uint32_t index,
	uint32_t payloadSize = 64,
	uint64_t seed = 0x8037020261211ULL);

} // namespace rp
