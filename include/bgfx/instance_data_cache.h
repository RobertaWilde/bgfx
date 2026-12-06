#ifndef BGFX_INSTANCE_DATA_CACHE_H_HEADER_GUARD
#define BGFX_INSTANCE_DATA_CACHE_H_HEADER_GUARD

#include <cstdint>
#include <vector>

namespace bgfx
{

constexpr uint32_t BGFX_INSTANCE_DATA_INVALID_SLOT = UINT32_MAX;
constexpr uint32_t BGFX_INSTANCE_DATA_STRIDE_ALIGNMENT = 16;

enum class InstanceDataCacheStatus : uint8_t
{
	Ok = 0,
	InvalidConfig,
	InvalidData,
	NotFound,
	AlreadyExists,
	CapacityExceeded,
	DataTooLarge,
	StrideTooSmall,
	SizeOverflow,
};

const char* instanceDataCacheStatusName(InstanceDataCacheStatus _status);

/// One row of the persistent instance table.
///
/// Rows are kept sorted by ascending `id`. `slot` addresses the stable staging
/// row and survives unrelated additions and removals. `dirty` is set when the
/// instance payload needs to be copied to the packed submission buffer.
/// `version` changes on every payload update and on slot reuse/layout changes.
struct InstanceDataRecord
{
	uint32_t id = 0;
	uint32_t slot = BGFX_INSTANCE_DATA_INVALID_SLOT;
	uint32_t version = 0;
	uint32_t size = 0;
	bool dirty = false;
};

/// A contiguous run of packed instance rows that changed since the previous
/// commit. `offset` and `size` are byte ranges suitable for a dynamic vertex
/// buffer update; `firstInstance` and `numInstances` are instance indices.
struct InstanceDataUploadRange
{
	uint32_t firstInstance = 0;
	uint32_t numInstances = 0;
	uint32_t offset = 0;
	uint32_t size = 0;
};

struct InstanceDataUpdate
{
	uint32_t id = 0;            //!< Existing instance ID.
	const void* data = nullptr; //!< New payload, may be null when `size` is zero.
	uint32_t size = 0;          //!< Payload size in bytes; tail is zero-filled.
};

struct InstanceDataCacheConfig
{
	uint32_t initialCapacity = 0;
	uint32_t stride = BGFX_INSTANCE_DATA_STRIDE_ALIGNMENT;
	/// Grows the stride to the next 16-byte boundary when an instance payload
	/// exceeds the current stride.
	bool autoGrowStride = true;
};

struct InstanceDataCacheStats
{
	uint32_t instanceCount = 0;
	uint32_t capacity = 0;
	uint32_t stride = 0;
	uint32_t dirtyCount = 0;
	uint32_t freeSlotCount = 0;
	uint32_t lastVersion = 0;
	uint64_t added = 0;
	uint64_t updated = 0;
	uint64_t removed = 0;
	uint64_t rejected = 0;
	uint64_t slotsReused = 0;
	uint64_t strideChanges = 0;
	uint64_t commits = 0;
	uint32_t lastCommitCopiedInstances = 0;
	uint32_t lastCommitRangeCount = 0;
	uint64_t lastCommitBytes = 0;
};

class InstanceDataCache
{
public:
	InstanceDataCache();
	explicit InstanceDataCache(const InstanceDataCacheConfig& _config);

	InstanceDataCacheStatus configure(const InstanceDataCacheConfig& _config);

	/// Changes the packed row size. Existing payloads are preserved and all
	/// live rows are marked dirty because their byte offsets changed.
	InstanceDataCacheStatus setStride(uint32_t _stride);

	/// Grows stable data slots. Requests below the live instance count are
	/// rejected. Freed slots are reused in LIFO order.
	InstanceDataCacheStatus reserve(uint32_t _capacity);

	InstanceDataCacheStatus addInstance(uint32_t _id, const void* _data, uint32_t _size);
	InstanceDataCacheStatus addInstance(uint32_t _id, const void* _data);

	InstanceDataCacheStatus updateInstance(uint32_t _id, const void* _data, uint32_t _size);
	InstanceDataCacheStatus updateInstance(uint32_t _id, const void* _data);

	/// Updates a batch of existing instances. Rows are still inserted into the
	/// stable ID table in ascending order; only the supplied rows are copied.
	/// Valid entries are applied even when another entry is missing.
	InstanceDataCacheStatus updateInstances(const InstanceDataUpdate* _updates, uint32_t _count);

	/// Adds a missing ID or updates an existing ID.
	InstanceDataCacheStatus setInstance(uint32_t _id, const void* _data, uint32_t _size);
	InstanceDataCacheStatus setInstance(uint32_t _id, const void* _data);

	InstanceDataCacheStatus removeInstance(uint32_t _id);

	/// Copies only dirty rows into the packed ID-sorted buffer and replaces the
	/// upload range list. Call this immediately before submitting the instance
	/// buffer. Structural edits copy the affected suffix; an unchanged frame
	/// leaves the packed buffer untouched.
	InstanceDataCacheStatus commit();

	/// Alias used by submit-oriented integrations.
	InstanceDataCacheStatus flush() { return commit(); }

	bool contains(uint32_t _id) const;
	uint32_t slotForId(uint32_t _id) const;
	const InstanceDataRecord* recordForId(uint32_t _id) const;
	bool versionForId(uint32_t _id, uint32_t* _version) const;
	bool isDirty(uint32_t _id) const;

	uint32_t count() const { return static_cast<uint32_t>(m_records.size()); }
	uint32_t instanceCount() const { return count(); }
	uint32_t capacity() const { return m_capacity; }
	uint32_t stride() const { return m_stride; }
	uint32_t packedSize() const;
	const InstanceDataCacheConfig& config() const { return m_config; }
	const InstanceDataCacheStats& stats() const { return m_stats; }
	const InstanceDataRecord& record(uint32_t _sortedIndex) const { return m_records[_sortedIndex]; }
	const InstanceDataRecord* records() const { return m_records.empty() ? nullptr : m_records.data(); }

	/// Packed rows, sorted by instance ID. Valid after `commit()`.
	const void* data() const { return m_packedData.empty() ? nullptr : m_packedData.data(); }
	void* data() { return m_packedData.empty() ? nullptr : m_packedData.data(); }
	uint32_t dataSize() const { return packedSize(); }

	const InstanceDataUploadRange* uploadRanges() const
	{
		return m_uploadRanges.empty() ? nullptr : m_uploadRanges.data();
	}

	uint32_t uploadRangeCount() const { return static_cast<uint32_t>(m_uploadRanges.size()); }

	uint32_t lastAllocatedSlot() const { return m_lastAllocatedSlot; }
	uint32_t lastRemovedSlot() const { return m_lastRemovedSlot; }
	uint32_t lastRemovedVersion() const { return m_lastRemovedVersion; }
	bool structureDirty() const { return m_structureDirty; }

	void clear();
	void resetStats() { m_stats = InstanceDataCacheStats{}; syncStats(); }

	/// Structural sanity check used by tests and diagnostics.
	bool validate(bool _requireClean = false) const;

private:
	struct Slot
	{
		uint32_t id = 0;
		uint32_t sortedIndex = BGFX_INSTANCE_DATA_INVALID_SLOT;
		bool occupied = false;
		bool used = false;
	};

	struct HashEntry
	{
		uint32_t id = 0;
		uint32_t slot = BGFX_INSTANCE_DATA_INVALID_SLOT;
		uint32_t hash = 0;
		uint8_t state = 0;
	};

	InstanceDataCacheStatus init(const InstanceDataCacheConfig& _config);
	InstanceDataCacheStatus ensureCapacity(uint32_t _capacity);
	InstanceDataCacheStatus ensureStride(uint32_t _size);
	InstanceDataCacheStatus writePayload(uint32_t _sortedIndex, const void* _data, uint32_t _size);
	void markDirty(uint32_t _sortedIndex);
	uint32_t nextVersion();
	uint32_t allocateSlot();
	void releaseSlot(uint32_t _slot);
	void updatePositions(uint32_t _begin);
	uint32_t lowerBound(uint32_t _id) const;
	uint32_t slotForIdInternal(uint32_t _id) const;
	void rebuildHash(uint32_t _entryCount);
	void updateDenseSlot(uint32_t _id, uint32_t _slot);
	void rebuildDenseLookup();
	void appendUploadRange(uint32_t _firstInstance);
	void syncStats();
	bool dataSizeOk(uint32_t _capacity, uint32_t _stride) const;
	uint32_t alignStride(uint32_t _stride) const;

	InstanceDataCacheConfig m_config;
	InstanceDataCacheStats m_stats;
	std::vector<InstanceDataRecord> m_records;
	std::vector<Slot> m_slots;
	std::vector<uint32_t> m_freeSlots;
	std::vector<InstanceDataUploadRange> m_uploadRanges;
	std::vector<uint8_t> m_slotData;
	std::vector<uint8_t> m_packedData;
	std::vector<uint32_t> m_lastCommittedSlots;
	std::vector<HashEntry> m_hash;
	std::vector<uint32_t> m_denseSlots;
	uint32_t m_capacity = 0;
	uint32_t m_stride = BGFX_INSTANCE_DATA_STRIDE_ALIGNMENT;
	uint32_t m_hashMask = 0;
	uint32_t m_hashUsed = 0;
	uint32_t m_denseMin = 0;
	uint32_t m_denseMax = 0;
	uint32_t m_nextVersion = 0;
	uint32_t m_dirtyCount = 0;
	uint32_t m_lastAllocatedSlot = BGFX_INSTANCE_DATA_INVALID_SLOT;
	uint32_t m_lastRemovedSlot = BGFX_INSTANCE_DATA_INVALID_SLOT;
	uint32_t m_lastRemovedVersion = 0;
	bool m_structureDirty = false;
	bool m_configured = false;
	bool m_denseDisabled = false;
};

} // namespace bgfx

#endif // BGFX_INSTANCE_DATA_CACHE_H_HEADER_GUARD
