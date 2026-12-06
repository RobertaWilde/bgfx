#include "bgfx/instance_data_cache.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace bgfx
{

namespace
{

constexpr uint8_t kHashEmpty = 0;
constexpr uint8_t kHashOccupied = 1;
constexpr uint8_t kHashTombstone = 2;

uint32_t hashId(uint32_t _id)
{
	uint32_t hash = _id;
	hash ^= hash >> 16;
	hash *= UINT32_C(0x7feb352d);
	hash ^= hash >> 15;
	hash *= UINT32_C(0x846ca68b);
	hash ^= hash >> 16;
	return hash;
}

uint32_t nextPowerOfTwo(uint32_t _value)
{
	if (0 == _value)
	{
		return 1;
	}

	--_value;
	_value |= _value >> 1;
	_value |= _value >> 2;
	_value |= _value >> 4;
	_value |= _value >> 8;
	_value |= _value >> 16;
	return _value + 1;
}

} // namespace

const char* instanceDataCacheStatusName(InstanceDataCacheStatus _status)
{
	switch (_status)
	{
	case InstanceDataCacheStatus::Ok:              return "Ok";
	case InstanceDataCacheStatus::InvalidConfig:   return "InvalidConfig";
	case InstanceDataCacheStatus::InvalidData:     return "InvalidData";
	case InstanceDataCacheStatus::NotFound:        return "NotFound";
	case InstanceDataCacheStatus::AlreadyExists:   return "AlreadyExists";
	case InstanceDataCacheStatus::CapacityExceeded:return "CapacityExceeded";
	case InstanceDataCacheStatus::DataTooLarge:    return "DataTooLarge";
	case InstanceDataCacheStatus::StrideTooSmall:  return "StrideTooSmall";
	case InstanceDataCacheStatus::SizeOverflow:    return "SizeOverflow";
	}

	return "Unknown";
}

InstanceDataCache::InstanceDataCache()
{
	(void)init(InstanceDataCacheConfig{});
}

InstanceDataCache::InstanceDataCache(const InstanceDataCacheConfig& _config)
{
	(void)init(_config);
}

InstanceDataCacheStatus InstanceDataCache::init(const InstanceDataCacheConfig& _config)
{
	if (_config.stride == 0)
	{
		return InstanceDataCacheStatus::InvalidConfig;
	}

	const uint32_t stride = alignStride(_config.stride);
	if (stride == 0
	||  !dataSizeOk(_config.initialCapacity, stride))
	{
		return InstanceDataCacheStatus::InvalidConfig;
	}

	m_config = _config;
	m_config.stride = stride;
	m_stride = stride;
	m_capacity = 0;
	m_hashMask = 0;
	m_hashUsed = 0;
	m_denseMin = 0;
	m_denseMax = 0;
	m_nextVersion = 0;
	m_dirtyCount = 0;
	m_lastAllocatedSlot = BGFX_INSTANCE_DATA_INVALID_SLOT;
	m_lastRemovedSlot = BGFX_INSTANCE_DATA_INVALID_SLOT;
	m_lastRemovedVersion = 0;
	m_structureDirty = false;
	m_records.clear();
	m_slots.clear();
	m_freeSlots.clear();
	m_uploadRanges.clear();
	m_slotData.clear();
	m_packedData.clear();
	m_lastCommittedSlots.clear();
	m_hash.clear();
	m_denseSlots.clear();
	m_denseDisabled = false;
	m_stats = InstanceDataCacheStats{};
	m_configured = true;

	if (_config.initialCapacity != 0)
	{
		const InstanceDataCacheStatus status = ensureCapacity(_config.initialCapacity);
		if (status != InstanceDataCacheStatus::Ok)
		{
			m_configured = false;
			return status;
		}
	}

	syncStats();
	return InstanceDataCacheStatus::Ok;
}

InstanceDataCacheStatus InstanceDataCache::configure(const InstanceDataCacheConfig& _config)
{
	return init(_config);
}

uint32_t InstanceDataCache::alignStride(uint32_t _stride) const
{
	if (_stride > UINT32_MAX - (BGFX_INSTANCE_DATA_STRIDE_ALIGNMENT - 1))
	{
		return 0;
	}

	return (_stride + BGFX_INSTANCE_DATA_STRIDE_ALIGNMENT - 1)
	     & ~(BGFX_INSTANCE_DATA_STRIDE_ALIGNMENT - 1);
}

bool InstanceDataCache::dataSizeOk(uint32_t _capacity, uint32_t _stride) const
{
	return uint64_t(_capacity) * uint64_t(_stride) <= uint64_t(UINT32_MAX);
}

InstanceDataCacheStatus InstanceDataCache::reserve(uint32_t _capacity)
{
	if (!m_configured)
	{
		return InstanceDataCacheStatus::InvalidConfig;
	}

	if (_capacity < count())
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::CapacityExceeded;
	}

	return ensureCapacity(_capacity);
}

InstanceDataCacheStatus InstanceDataCache::ensureCapacity(uint32_t _capacity)
{
	if (_capacity <= m_capacity)
	{
		return InstanceDataCacheStatus::Ok;
	}

	if (!dataSizeOk(_capacity, m_stride))
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::SizeOverflow;
	}

	const uint32_t oldCapacity = m_capacity;
	const uint32_t oldStride = m_stride;

	std::vector<Slot> slots(_capacity);
	std::vector<uint8_t> slotData(size_t(_capacity) * size_t(oldStride), 0);

	uint32_t highestLiveSlot = 0;
	uint32_t liveCount = 0;
	for (const InstanceDataRecord& record : m_records)
	{
		highestLiveSlot = std::max(highestLiveSlot, record.slot);
		++liveCount;
	}

	const bool preserveSlots = liveCount == 0 || highestLiveSlot < _capacity;
	if (preserveSlots)
	{
		for (uint32_t slotIndex = 0; slotIndex < oldCapacity; ++slotIndex)
		{
			slots[slotIndex] = m_slots[slotIndex];
			if (m_slots[slotIndex].occupied)
			{
				std::memcpy(
					slotData.data() + size_t(slotIndex) * oldStride,
					m_slotData.data() + size_t(slotIndex) * oldStride,
					oldStride
					);
			}
		}
	}
	else
	{
		uint32_t nextSlot = 0;
		for (InstanceDataRecord& record : m_records)
		{
			const uint32_t oldSlot = record.slot;
			record.slot = nextSlot;
			slots[nextSlot].id = record.id;
			slots[nextSlot].occupied = true;
			slots[nextSlot].used = true;
			slots[nextSlot].sortedIndex = static_cast<uint32_t>(&record - m_records.data() );
			std::memcpy(
				slotData.data() + size_t(nextSlot) * oldStride,
				m_slotData.data() + size_t(oldSlot) * oldStride,
				oldStride
				);
			++nextSlot;
		}
	}

	m_slots = std::move(slots);
	m_slotData = std::move(slotData);
	m_capacity = _capacity;
	m_packedData.resize(size_t(_capacity) * size_t(m_stride) );
	m_lastCommittedSlots.clear();
	m_structureDirty = 0 < count();

	m_freeSlots.clear();
	for (uint32_t slotIndex = m_capacity; 0 < slotIndex; --slotIndex)
	{
		if (!m_slots[slotIndex - 1].occupied)
		{
			m_freeSlots.push_back(slotIndex - 1);
		}
	}

	rebuildHash(
		nextPowerOfTwo(
			std::max<uint32_t>(16, _capacity * 2)
			)
		);

	updatePositions(0);
	rebuildDenseLookup();
	syncStats();
	return InstanceDataCacheStatus::Ok;
}

InstanceDataCacheStatus InstanceDataCache::setStride(uint32_t _stride)
{
	if (!m_configured || _stride == 0)
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::InvalidConfig;
	}

	const uint32_t stride = alignStride(_stride);
	if (stride == 0
	||  !dataSizeOk(m_capacity, stride))
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::SizeOverflow;
	}

	if (stride == m_stride)
	{
		return InstanceDataCacheStatus::Ok;
	}

	for (const InstanceDataRecord& record : m_records)
	{
		if (record.size > stride)
		{
			++m_stats.rejected;
			syncStats();
			return InstanceDataCacheStatus::StrideTooSmall;
		}
	}

	const uint32_t oldStride = m_stride;
	std::vector<uint8_t> slotData(size_t(m_capacity) * size_t(stride), 0);

	for (uint32_t slotIndex = 0; slotIndex < m_capacity; ++slotIndex)
	{
		if (!m_slots[slotIndex].occupied)
		{
			continue;
		}

		const uint32_t sortedIndex = m_slots[slotIndex].sortedIndex;
		const uint32_t copySize = std::min(m_records[sortedIndex].size, stride);
		std::memcpy(
			slotData.data() + size_t(slotIndex) * stride,
			m_slotData.data() + size_t(slotIndex) * oldStride,
			copySize
			);
	}

	m_slotData = std::move(slotData);
	m_stride = stride;
	m_config.stride = stride;
	m_packedData.resize(size_t(m_capacity) * size_t(stride) );
	m_lastCommittedSlots.clear();
	m_structureDirty = 0 < count();

	for (InstanceDataRecord& record : m_records)
	{
		record.version = nextVersion();
		record.dirty = true;
	}
	m_dirtyCount = count();

	++m_stats.strideChanges;
	syncStats();
	return InstanceDataCacheStatus::Ok;
}

InstanceDataCacheStatus InstanceDataCache::addInstance(uint32_t _id, const void* _data)
{
	return addInstance(_id, _data, m_stride);
}

InstanceDataCacheStatus InstanceDataCache::addInstance(uint32_t _id, const void* _data, uint32_t _size)
{
	if (!m_configured)
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::InvalidConfig;
	}

	if (BGFX_INSTANCE_DATA_INVALID_SLOT != slotForIdInternal(_id) )
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::AlreadyExists;
	}

	if (nullptr == _data && 0 < _size)
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::InvalidData;
	}

	const InstanceDataCacheStatus strideStatus = ensureStride(_size);
	if (strideStatus != InstanceDataCacheStatus::Ok)
	{
		++m_stats.rejected;
		syncStats();
		return strideStatus;
	}

	if (m_freeSlots.empty() )
	{
		const uint64_t grewCapacity = m_capacity == 0
			? uint64_t(16)
			: std::max<uint64_t>(uint64_t(m_capacity) + 1, uint64_t(m_capacity) * 2)
			;
		if (grewCapacity > UINT32_MAX)
		{
			++m_stats.rejected;
			syncStats();
			return InstanceDataCacheStatus::SizeOverflow;
		}

		const InstanceDataCacheStatus capacityStatus = ensureCapacity(static_cast<uint32_t>(grewCapacity) );
		if (capacityStatus != InstanceDataCacheStatus::Ok)
		{
			return capacityStatus;
		}
	}

	const uint32_t slotIndex = allocateSlot();
	m_slots[slotIndex].id = _id;
	m_slots[slotIndex].occupied = true;
	m_slots[slotIndex].used = true;
	updateDenseSlot(_id, slotIndex);

	const uint32_t sortedIndex = lowerBound(_id);
	m_records.insert(
		m_records.begin() + ptrdiff_t(sortedIndex)
		, InstanceDataRecord{_id, slotIndex, 0, _size, false}
		);
	updatePositions(sortedIndex);
	m_slots[slotIndex].sortedIndex = sortedIndex;

	if (m_hash.empty()
	||  (m_hashUsed + 1) * 2 >= m_hash.size() )
	{
		rebuildHash(
			nextPowerOfTwo(
				std::max<uint32_t>(16, std::max<uint32_t>(m_capacity, count() + 1) * 2)
				)
			);
	}
	else
	{
		const uint32_t hash = hashId(_id);
		uint32_t probe = hash & m_hashMask;
		while (kHashOccupied == m_hash[probe].state)
		{
			probe = (probe + 1) & m_hashMask;
			}

		m_hash[probe].id = _id;
		m_hash[probe].slot = slotIndex;
		m_hash[probe].hash = hash;
		m_hash[probe].state = kHashOccupied;
		++m_hashUsed;
	}

	const InstanceDataCacheStatus writeStatus = writePayload(sortedIndex, _data, _size);
	if (writeStatus != InstanceDataCacheStatus::Ok)
	{
		return writeStatus;
	}

	m_structureDirty = true;
	++m_stats.added;
	syncStats();
	return InstanceDataCacheStatus::Ok;
}

InstanceDataCacheStatus InstanceDataCache::updateInstance(uint32_t _id, const void* _data)
{
	return updateInstance(_id, _data, m_stride);
}

InstanceDataCacheStatus InstanceDataCache::updateInstance(uint32_t _id, const void* _data, uint32_t _size)
{
	const uint32_t slotIndex = slotForIdInternal(_id);
	if (BGFX_INSTANCE_DATA_INVALID_SLOT == slotIndex)
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::NotFound;
	}

	if (nullptr == _data && 0 < _size)
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::InvalidData;
	}

	const InstanceDataCacheStatus strideStatus = ensureStride(_size);
	if (strideStatus != InstanceDataCacheStatus::Ok)
	{
		++m_stats.rejected;
		syncStats();
		return strideStatus;
	}

	const uint32_t sortedIndex = m_slots[slotIndex].sortedIndex;
	const InstanceDataCacheStatus status = writePayload(sortedIndex, _data, _size);
	if (status != InstanceDataCacheStatus::Ok)
	{
		++m_stats.rejected;
		syncStats();
		return status;
	}

	++m_stats.updated;
	syncStats();
	return InstanceDataCacheStatus::Ok;
}

InstanceDataCacheStatus InstanceDataCache::setInstance(uint32_t _id, const void* _data)
{
	return setInstance(_id, _data, m_stride);
}

InstanceDataCacheStatus InstanceDataCache::updateInstances(const InstanceDataUpdate* _updates, uint32_t _count)
{
	if (nullptr == _updates && 0 < _count)
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::InvalidData;
	}

	uint32_t maxSize = 0;
	for (uint32_t index = 0; index < _count; ++index)
	{
		if (nullptr == _updates[index].data && 0 < _updates[index].size)
		{
			++m_stats.rejected;
			syncStats();
			return InstanceDataCacheStatus::InvalidData;
		}
		maxSize = std::max(maxSize, _updates[index].size);
	}

	const InstanceDataCacheStatus strideStatus = ensureStride(maxSize);
	if (strideStatus != InstanceDataCacheStatus::Ok)
	{
		++m_stats.rejected;
		syncStats();
		return strideStatus;
	}

	InstanceDataCacheStatus result = InstanceDataCacheStatus::Ok;
	for (uint32_t index = 0; index < _count; ++index)
	{
		const InstanceDataUpdate& update = _updates[index];
		const uint32_t slotIndex = slotForIdInternal(update.id);
		if (BGFX_INSTANCE_DATA_INVALID_SLOT == slotIndex)
		{
			if (InstanceDataCacheStatus::Ok == result)
			{
				result = InstanceDataCacheStatus::NotFound;
			}
			continue;
		}

		const uint32_t sortedIndex = m_slots[slotIndex].sortedIndex;
		const InstanceDataCacheStatus status = writePayload(sortedIndex, update.data, update.size);
		if (InstanceDataCacheStatus::Ok == status)
		{
			++m_stats.updated;
		}
		else if (InstanceDataCacheStatus::Ok == result)
		{
			result = status;
		}
	}

	if (InstanceDataCacheStatus::Ok != result)
	{
		++m_stats.rejected;
	}

	syncStats();
	return result;
}

InstanceDataCacheStatus InstanceDataCache::setInstance(uint32_t _id, const void* _data, uint32_t _size)
{
	if (contains(_id) )
	{
		return updateInstance(_id, _data, _size);
	}

	return addInstance(_id, _data, _size);
}

InstanceDataCacheStatus InstanceDataCache::removeInstance(uint32_t _id)
{
	const uint32_t slotIndex = slotForIdInternal(_id);
	if (BGFX_INSTANCE_DATA_INVALID_SLOT == slotIndex)
	{
		++m_stats.rejected;
		syncStats();
		return InstanceDataCacheStatus::NotFound;
	}

	const uint32_t sortedIndex = m_slots[slotIndex].sortedIndex;
	if (m_records[sortedIndex].dirty)
	{
		--m_dirtyCount;
	}

	m_lastRemovedVersion = m_records[sortedIndex].version;
	m_records.erase(m_records.begin() + ptrdiff_t(sortedIndex) );
	updatePositions(sortedIndex);
	releaseSlot(slotIndex);
	updateDenseSlot(_id, BGFX_INSTANCE_DATA_INVALID_SLOT);

	const uint32_t hash = hashId(_id);
	uint32_t probe = hash & m_hashMask;
	for (;;)
	{
		const HashEntry& entry = m_hash[probe];
		if (kHashEmpty == entry.state)
		{
			break;
		}

		if (kHashOccupied == entry.state
		&&  entry.id == _id)
		{
			m_hash[probe].state = kHashTombstone;
			break;
		}
		probe = (probe + 1) & m_hashMask;
	}

	if (m_hashUsed * 2 >= m_hash.size() )
	{
		rebuildHash(static_cast<uint32_t>(m_hash.size() ) );
	}

	m_structureDirty = true;
	++m_stats.removed;
	syncStats();
	return InstanceDataCacheStatus::Ok;
}

InstanceDataCacheStatus InstanceDataCache::commit()
{
	if (!m_configured)
	{
		return InstanceDataCacheStatus::InvalidConfig;
	}

	m_uploadRanges.clear();
	uint32_t copiedInstances = 0;

	if (!m_structureDirty && m_dirtyCount == 0)
	{
		++m_stats.commits;
		m_stats.lastCommitCopiedInstances = 0;
		m_stats.lastCommitRangeCount = 0;
		m_stats.lastCommitBytes = 0;
		syncStats();
		return InstanceDataCacheStatus::Ok;
	}

	for (uint32_t sortedIndex = 0, num = count(); sortedIndex < num; ++sortedIndex)
	{
		const InstanceDataRecord& record = m_records[sortedIndex];
		bool copyRow = record.dirty;

		if (m_structureDirty)
		{
			copyRow = copyRow
				|| sortedIndex >= m_lastCommittedSlots.size()
				|| m_lastCommittedSlots[sortedIndex] != record.slot
				;
		}

		if (copyRow)
		{
			std::memcpy(
				m_packedData.data() + size_t(sortedIndex) * m_stride
				, m_slotData.data() + size_t(record.slot) * m_stride
				, m_stride
				);
			appendUploadRange(sortedIndex);
			++copiedInstances;
		}
	}

	for (InstanceDataRecord& record : m_records)
	{
		record.dirty = false;
	}

	if (m_structureDirty)
	{
		m_lastCommittedSlots.clear();
		m_lastCommittedSlots.reserve(count());
		for (const InstanceDataRecord& record : m_records)
		{
			m_lastCommittedSlots.push_back(record.slot);
		}
	}

	m_dirtyCount = 0;
	m_structureDirty = false;
	++m_stats.commits;
	m_stats.lastCommitCopiedInstances = copiedInstances;
	m_stats.lastCommitRangeCount = static_cast<uint32_t>(m_uploadRanges.size() );
	m_stats.lastCommitBytes = uint64_t(copiedInstances) * m_stride;
	syncStats();
	return InstanceDataCacheStatus::Ok;
}

void InstanceDataCache::clear()
{
	m_records.clear();
	m_freeSlots.clear();
	for (uint32_t slotIndex = m_capacity; 0 < slotIndex; --slotIndex)
	{
		Slot& slot = m_slots[slotIndex - 1];
		slot.id = 0;
		slot.sortedIndex = BGFX_INSTANCE_DATA_INVALID_SLOT;
		slot.occupied = false;
		slot.used = false;
		m_freeSlots.push_back(slotIndex - 1);
	}

	m_uploadRanges.clear();
	m_lastCommittedSlots.clear();
	m_dirtyCount = 0;
	m_structureDirty = false;
	m_lastAllocatedSlot = BGFX_INSTANCE_DATA_INVALID_SLOT;
	m_lastRemovedSlot = BGFX_INSTANCE_DATA_INVALID_SLOT;
	m_lastRemovedVersion = 0;
	m_denseSlots.clear();
	m_denseMin = 0;
	m_denseMax = 0;
	m_denseDisabled = false;

	rebuildHash(
		nextPowerOfTwo(
			std::max<uint32_t>(16, m_capacity * 2)
			)
		);

	syncStats();
}

bool InstanceDataCache::contains(uint32_t _id) const
{
	return BGFX_INSTANCE_DATA_INVALID_SLOT != slotForIdInternal(_id);
}

uint32_t InstanceDataCache::slotForId(uint32_t _id) const
{
	return slotForIdInternal(_id);
}

const InstanceDataRecord* InstanceDataCache::recordForId(uint32_t _id) const
{
	const uint32_t slotIndex = slotForIdInternal(_id);
	if (BGFX_INSTANCE_DATA_INVALID_SLOT == slotIndex)
	{
		return nullptr;
	}

	return &m_records[m_slots[slotIndex].sortedIndex];
}

bool InstanceDataCache::versionForId(uint32_t _id, uint32_t* _version) const
{
	const InstanceDataRecord* record = recordForId(_id);
	if (nullptr == record)
	{
		return false;
	}

	if (nullptr != _version)
	{
		*_version = record->version;
	}
	return true;
}

bool InstanceDataCache::isDirty(uint32_t _id) const
{
	const InstanceDataRecord* record = recordForId(_id);
	return nullptr != record && record->dirty;
}

uint32_t InstanceDataCache::packedSize() const
{
	return count() * m_stride;
}

InstanceDataCacheStatus InstanceDataCache::ensureStride(uint32_t _size)
{
	if (_size <= m_stride)
	{
		return InstanceDataCacheStatus::Ok;
	}

	if (!m_config.autoGrowStride)
	{
		return InstanceDataCacheStatus::DataTooLarge;
	}

	const uint32_t stride = alignStride(_size);
	if (stride == 0)
	{
		return InstanceDataCacheStatus::SizeOverflow;
	}

	return setStride(stride);
}

InstanceDataCacheStatus InstanceDataCache::writePayload(uint32_t _sortedIndex, const void* _data, uint32_t _size)
{
	if (_size > m_stride)
	{
		return InstanceDataCacheStatus::DataTooLarge;
	}

	InstanceDataRecord& record = m_records[_sortedIndex];
	uint8_t* row = m_slotData.data() + size_t(record.slot) * m_stride;

	if (_size == m_stride && nullptr != _data)
	{
		std::memcpy(row, _data, m_stride);
	}
	else
	{
		std::memset(row, 0, m_stride);
		if (0 < _size && nullptr != _data)
		{
			std::memcpy(row, _data, _size);
		}
	}

	record.size = _size;
	markDirty(_sortedIndex);
	return InstanceDataCacheStatus::Ok;
}

void InstanceDataCache::markDirty(uint32_t _sortedIndex)
{
	InstanceDataRecord& record = m_records[_sortedIndex];
	if (!record.dirty)
	{
		record.dirty = true;
		++m_dirtyCount;
	}

	record.version = nextVersion();
}

uint32_t InstanceDataCache::nextVersion()
{
	++m_nextVersion;
	if (0 == m_nextVersion)
	{
		++m_nextVersion;
	}
	return m_nextVersion;
}

uint32_t InstanceDataCache::allocateSlot()
{
	const uint32_t slotIndex = m_freeSlots.back();
	m_freeSlots.pop_back();
	m_lastAllocatedSlot = slotIndex;

	if (m_slots[slotIndex].used)
	{
		++m_stats.slotsReused;
	}

	m_slots[slotIndex].occupied = false;
	m_slots[slotIndex].sortedIndex = BGFX_INSTANCE_DATA_INVALID_SLOT;
	return slotIndex;
}

void InstanceDataCache::releaseSlot(uint32_t _slot)
{
	Slot& slot = m_slots[_slot];
	if (slot.occupied)
	{
		slot.occupied = false;
		slot.sortedIndex = BGFX_INSTANCE_DATA_INVALID_SLOT;
		m_freeSlots.push_back(_slot);
	}

	m_lastRemovedSlot = _slot;
}

void InstanceDataCache::updatePositions(uint32_t _begin)
{
	for (uint32_t sortedIndex = _begin, num = count(); sortedIndex < num; ++sortedIndex)
	{
		m_slots[m_records[sortedIndex].slot].sortedIndex = sortedIndex;
	}
}

uint32_t InstanceDataCache::lowerBound(uint32_t _id) const
{
	uint32_t first = 0;
	uint32_t num = count();

	while (0 < num)
	{
		const uint32_t step = num / 2;
		const uint32_t index = first + step;

		if (m_records[index].id < _id)
		{
			first = index + 1;
			num -= step + 1;
		}
		else
		{
			num = step;
		}
	}

	return first;
}

uint32_t InstanceDataCache::slotForIdInternal(uint32_t _id) const
{
	if (!m_denseSlots.empty()
	&&  _id >= m_denseMin
	&&  _id <= m_denseMax)
	{
		return m_denseSlots[_id - m_denseMin];
	}

	if (m_hash.empty() )
	{
		return BGFX_INSTANCE_DATA_INVALID_SLOT;
	}

	const uint32_t hash = hashId(_id);
	uint32_t probe = hash & m_hashMask;

	for (;;)
	{
		const HashEntry& entry = m_hash[probe];
		if (kHashEmpty == entry.state)
		{
			return BGFX_INSTANCE_DATA_INVALID_SLOT;
		}

		if (kHashOccupied == entry.state
		&&  entry.hash == hash
		&&  entry.id == _id)
		{
			return entry.slot;
		}

		probe = (probe + 1) & m_hashMask;
	}
}

void InstanceDataCache::updateDenseSlot(uint32_t _id, uint32_t _slot)
{
	if (m_denseDisabled)
	{
		return;
	}

	const uint64_t maxSpan = std::max<uint64_t>(
		UINT64_C(1024)
		, uint64_t(m_capacity) * 4
		);

	if (m_denseSlots.empty() )
	{
		m_denseMin = _id;
		m_denseMax = _id;
		m_denseSlots.push_back(_slot);
		return;
	}

	if (_id >= m_denseMin && _id <= m_denseMax)
	{
		m_denseSlots[_id - m_denseMin] = _slot;
		return;
	}

	if (_id > m_denseMax)
	{
		const uint64_t span = uint64_t(_id) - m_denseMin + 1;
		if (span > maxSpan)
		{
			m_denseSlots.clear();
			m_denseDisabled = true;
			return;
		}

		const size_t newSize = size_t(span);
		const size_t oldSize = m_denseSlots.size();
		m_denseSlots.resize(newSize, BGFX_INSTANCE_DATA_INVALID_SLOT);
		if (newSize > oldSize)
		{
			std::fill(
				m_denseSlots.begin() + ptrdiff_t(oldSize)
				, m_denseSlots.end()
				, BGFX_INSTANCE_DATA_INVALID_SLOT
				);
		}
		m_denseMax = _id;
		m_denseSlots[_id - m_denseMin] = _slot;
		return;
	}

	const uint64_t span = uint64_t(m_denseMax) - _id + 1;
	if (span > maxSpan)
	{
		m_denseSlots.clear();
		m_denseDisabled = true;
		return;
	}

	const size_t insertCount = size_t(uint64_t(m_denseMin) - _id);
	m_denseSlots.insert(
		m_denseSlots.begin()
		, insertCount
		, BGFX_INSTANCE_DATA_INVALID_SLOT
		);
	m_denseMin = _id;
	m_denseSlots[_id - m_denseMin] = _slot;
}

void InstanceDataCache::rebuildDenseLookup()
{
	m_denseSlots.clear();
	m_denseMin = 0;
	m_denseMax = 0;
	m_denseDisabled = false;

	if (count() == 0)
	{
		return;
	}

	uint32_t minId = m_records.front().id;
	uint32_t maxId = m_records.back().id;
	const uint64_t span = uint64_t(maxId) - minId + 1;
	const uint64_t maxSpan = std::max<uint64_t>(
		UINT64_C(1024)
		, uint64_t(m_capacity) * 4
		);

	if (span > maxSpan)
	{
		m_denseDisabled = true;
		return;
	}

	m_denseMin = minId;
	m_denseMax = maxId;
	m_denseSlots.assign(size_t(span), BGFX_INSTANCE_DATA_INVALID_SLOT);
	for (const InstanceDataRecord& record : m_records)
	{
		m_denseSlots[record.id - m_denseMin] = record.slot;
	}
}

void InstanceDataCache::rebuildHash(uint32_t _entryCount)
{
	uint32_t entryCount = std::max<uint32_t>(16, nextPowerOfTwo(_entryCount) );
	m_hash.assign(entryCount, HashEntry{});
	m_hashMask = entryCount - 1;
	m_hashUsed = 0;

	for (uint32_t slotIndex = 0; slotIndex < m_capacity; ++slotIndex)
	{
		const Slot& slot = m_slots[slotIndex];
		if (!slot.occupied)
		{
			continue;
		}

		const uint32_t hash = hashId(slot.id);
		uint32_t probe = hash & m_hashMask;
		while (kHashOccupied == m_hash[probe].state)
		{
			probe = (probe + 1) & m_hashMask;
		}

		m_hash[probe].id = slot.id;
		m_hash[probe].slot = slotIndex;
		m_hash[probe].hash = hash;
		m_hash[probe].state = kHashOccupied;
		++m_hashUsed;
	}
}

void InstanceDataCache::appendUploadRange(uint32_t _firstInstance)
{
	if (!m_uploadRanges.empty() )
	{
		InstanceDataUploadRange& range = m_uploadRanges.back();
		if (range.firstInstance + range.numInstances == _firstInstance)
		{
			++range.numInstances;
			range.size += m_stride;
			return;
		}
	}

	m_uploadRanges.push_back(
		InstanceDataUploadRange{
			_firstInstance,
			1,
			_firstInstance * m_stride,
			m_stride,
		}
		);
}

void InstanceDataCache::syncStats()
{
	m_stats.instanceCount = count();
	m_stats.capacity = m_capacity;
	m_stats.stride = m_stride;
	m_stats.dirtyCount = m_dirtyCount;
	m_stats.freeSlotCount = static_cast<uint32_t>(m_freeSlots.size() );
	m_stats.lastVersion = m_nextVersion;
}

bool InstanceDataCache::validate(bool _requireClean) const
{
	if (!m_configured)
	{
		return false;
	}

	if (!dataSizeOk(m_capacity, m_stride) )
	{
		return false;
	}

	if (m_slotData.size() != size_t(m_capacity) * m_stride
	||  m_packedData.size() != size_t(m_capacity) * m_stride)
	{
		return false;
	}

	if (m_slots.size() != m_capacity)
	{
		return false;
	}

	uint32_t occupiedCount = 0;
	for (uint32_t slotIndex = 0; slotIndex < m_capacity; ++slotIndex)
	{
		const Slot& slot = m_slots[slotIndex];
		if (slot.occupied)
		{
			++occupiedCount;
			if (slot.sortedIndex >= count() )
			{
				return false;
			}

			const InstanceDataRecord& record = m_records[slot.sortedIndex];
			if (record.slot != slotIndex
			||  record.id != slot.id
			||  record.size > m_stride)
			{
				return false;
			}
		}
	}

	if (occupiedCount != count()
	||  m_freeSlots.size() != m_capacity - count() )
	{
		return false;
	}

	for (uint32_t sortedIndex = 0; sortedIndex < count(); ++sortedIndex)
	{
		const InstanceDataRecord& record = m_records[sortedIndex];
		if (record.slot >= m_capacity)
		{
			return false;
		}

		if (0 < sortedIndex && m_records[sortedIndex - 1].id >= record.id)
		{
			return false;
		}

		if (slotForIdInternal(record.id) != record.slot)
		{
			return false;
		}

		if (!m_denseSlots.empty()
		&&  record.id >= m_denseMin
		&&  record.id <= m_denseMax
		&&  m_denseSlots[record.id - m_denseMin] != record.slot)
		{
			return false;
		}
	}

	if (!m_structureDirty
	&&  m_lastCommittedSlots.size() != count() )
	{
		return false;
	}

	for (uint32_t index = 0, num = static_cast<uint32_t>(m_lastCommittedSlots.size() ); index < num; ++index)
	{
		if (!m_structureDirty
		&&  m_lastCommittedSlots[index] != m_records[index].slot)
		{
			return false;
		}
	}

	if (_requireClean
	&&  (0 < m_dirtyCount || m_structureDirty) )
	{
		return false;
	}

	return true;
}

} // namespace bgfx
