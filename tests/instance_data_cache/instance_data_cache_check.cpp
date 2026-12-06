#include "bgfx/instance_data_cache.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

using namespace bgfx;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                              \
	do                                                                                                \
	{                                                                                                 \
		if (!(condition))                                                                             \
		{                                                                                             \
			std::printf("CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #condition);                 \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

#define CHECK_EQ(actual, expected)                                                                   \
	do                                                                                                \
	{                                                                                                 \
		const auto checkActual_ = (actual);                                                           \
		const auto checkExpected_ = (expected);                                                       \
		if (!(checkActual_ == checkExpected_))                                                        \
		{                                                                                             \
			std::printf("CHECK_EQ failed %s:%d: %llu != %llu\n",                                     \
				__FILE__, __LINE__,                                                                  \
				static_cast<unsigned long long>(checkActual_),                                       \
				static_cast<unsigned long long>(checkExpected_));                                    \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

#define CHECK_NE(actual, expected)                                                                   \
	do                                                                                                \
	{                                                                                                 \
		const auto checkActual_ = (actual);                                                           \
		const auto checkExpected_ = (expected);                                                       \
		if (checkActual_ == checkExpected_)                                                           \
		{                                                                                             \
			std::printf("CHECK_NE failed %s:%d: %llu == %llu\n",                                     \
				__FILE__, __LINE__,                                                                  \
				static_cast<unsigned long long>(checkActual_),                                       \
				static_cast<unsigned long long>(checkExpected_));                                    \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

#define CHECK_STATUS(expression, expected)                                                           \
	do                                                                                                \
	{                                                                                                 \
		const InstanceDataCacheStatus checkStatus_ = (expression);                                    \
		if (checkStatus_ != (expected))                                                               \
		{                                                                                             \
			std::printf("CHECK_STATUS failed %s:%d: %s != %s\n",                                      \
				__FILE__, __LINE__,                                                                  \
				instanceDataCacheStatusName(checkStatus_),                                           \
				instanceDataCacheStatusName(expected));                                              \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

using Row16 = std::array<uint8_t, 16>;

InstanceDataCacheConfig makeConfig(uint32_t _capacity, uint32_t _stride = 16, bool _autoGrow = true)
{
	InstanceDataCacheConfig config;
	config.initialCapacity = _capacity;
	config.stride = _stride;
	config.autoGrowStride = _autoGrow;
	return config;
}

Row16 makeRow(uint32_t _id, uint32_t _value, uint8_t _tag = 0xa5)
{
	Row16 row{};
	const uint32_t words[2] = {_id, _value};
	std::memcpy(row.data(), words, sizeof(words));
	for (uint32_t index = 8; index < row.size(); ++index)
	{
		row[index] = uint8_t(_tag + index);
	}
	return row;
}

uint32_t readU32(const void* _data, uint32_t _index)
{
	uint32_t value = 0;
	std::memcpy(&value, static_cast<const uint8_t*>(_data) + _index * sizeof(uint32_t), sizeof(value));
	return value;
}

const uint8_t* rowAt(const InstanceDataCache& _cache, uint32_t _sortedIndex)
{
	return static_cast<const uint8_t*>(_cache.data() ) + size_t(_sortedIndex) * _cache.stride();
}

void checkSortedRows(
	const InstanceDataCache& _cache,
	const std::map<uint32_t, std::vector<uint8_t> >& _expected)
{
	CHECK(_cache.validate() );
	CHECK_EQ(_cache.count(), _expected.size() );

	auto expectedIt = _expected.begin();
	std::vector<uint32_t> seenSlots;
	seenSlots.reserve(_cache.count() );

	for (uint32_t index = 0; index < _cache.count(); ++index, ++expectedIt)
	{
		const InstanceDataRecord& record = _cache.record(index);
		CHECK_EQ(record.id, expectedIt->first);
		CHECK(record.slot < _cache.capacity() );
		CHECK(record.version != 0);
		CHECK_EQ(_cache.slotForId(record.id), record.slot);
		CHECK_EQ(_cache.recordForId(record.id)->id, record.id);

		for (uint32_t previous = 0; previous < index; ++previous)
		{
			CHECK_NE(record.slot, _cache.record(previous).slot);
		}

		const uint8_t* actual = rowAt(_cache, index);
		const uint32_t compareSize = std::min<uint32_t>(
			static_cast<uint32_t>(expectedIt->second.size() )
			, _cache.stride()
			);
		CHECK(std::memcmp(actual, expectedIt->second.data(), compareSize) == 0);

		for (uint32_t byteIndex = static_cast<uint32_t>(expectedIt->second.size() ); byteIndex < _cache.stride(); ++byteIndex)
		{
			CHECK_EQ(actual[byteIndex], 0);
		}

		seenSlots.push_back(record.slot);
	}

	CHECK_EQ(seenSlots.size(), _cache.count() );
}

void testStableSortAndInitialCommit()
{
	InstanceDataCacheConfig config;
	config.initialCapacity = 8;
	config.stride = 16;
	InstanceDataCache cache(config);
	CHECK(cache.validate(true) );

	const uint32_t ids[] = {42, 7, 99, 3, 81, 15};
	for (uint32_t index = 0; index < 6; ++index)
	{
		Row16 row = makeRow(ids[index], index + 1, uint8_t(index * 7) );
		CHECK_STATUS(cache.addInstance(ids[index], row.data(), row.size() ), InstanceDataCacheStatus::Ok);
	}

	CHECK_EQ(cache.stats().added, 6);
	CHECK_EQ(cache.stats().dirtyCount, 6);
	CHECK(cache.validate() );
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );
	CHECK_EQ(cache.stats().lastCommitCopiedInstances, 6);
	CHECK_EQ(cache.stats().lastCommitRangeCount, 1);
	CHECK_EQ(cache.uploadRanges()[0].firstInstance, 0);
	CHECK_EQ(cache.uploadRanges()[0].numInstances, 6);
	CHECK_EQ(cache.uploadRanges()[0].offset, 0);
	CHECK_EQ(cache.uploadRanges()[0].size, 6 * 16);

	const uint32_t sortedIds[] = {3, 7, 15, 42, 81, 99};
	for (uint32_t index = 0; index < 6; ++index)
	{
		const InstanceDataRecord& record = cache.record(index);
		CHECK_EQ(record.id, sortedIds[index]);
		CHECK_EQ(readU32(rowAt(cache, index), 0), sortedIds[index]);
	}

	const uint32_t oldSlot7 = cache.slotForId(7);
	const uint32_t oldSlot42 = cache.slotForId(42);

	Row16 inserted = makeRow(5, 77, 0x33);
	CHECK_STATUS(cache.addInstance(5, inserted.data(), inserted.size() ), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.slotForId(7), oldSlot7);
	CHECK_EQ(cache.slotForId(42), oldSlot42);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );

	CHECK_EQ(cache.record(0).id, 3);
	CHECK_EQ(cache.record(1).id, 5);
	CHECK_EQ(cache.record(2).id, 7);
	CHECK_EQ(readU32(rowAt(cache, 1), 0), 5);
	CHECK_EQ(readU32(rowAt(cache, 1), 1), 77);
}

void testIncrementalUpdateBeforeCommit()
{
	InstanceDataCache cache(makeConfig(4) );

	Row16 row10 = makeRow(10, 1);
	Row16 row20 = makeRow(20, 2);
	Row16 row30 = makeRow(30, 3);
	CHECK_STATUS(cache.addInstance(10, row10.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.addInstance(20, row20.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.addInstance(30, row30.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);

	const uint32_t versionBefore = cache.recordForId(20)->version;
	const uint32_t slotBefore = cache.slotForId(20);

	Row16 changed = makeRow(20, 0xfeed, 0x11);
	CHECK_STATUS(cache.updateInstance(20, changed.data(), 12), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.stats().dirtyCount, 1);
	CHECK(cache.isDirty(20) );
	CHECK(cache.recordForId(20)->version > versionBefore);
	CHECK_EQ(cache.slotForId(20), slotBefore);
	CHECK_EQ(cache.recordForId(20)->size, 12);
	CHECK_EQ(readU32(rowAt(cache, 1), 1), 2);

	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );
	CHECK_EQ(cache.stats().lastCommitCopiedInstances, 1);
	CHECK_EQ(cache.stats().lastCommitRangeCount, 1);
	CHECK_EQ(cache.uploadRanges()[0].firstInstance, 1);
	CHECK_EQ(cache.uploadRanges()[0].numInstances, 1);
	CHECK_EQ(cache.uploadRanges()[0].offset, 16);
	CHECK_EQ(cache.uploadRanges()[0].size, 16);
	CHECK_EQ(readU32(rowAt(cache, 1), 0), 20);
	CHECK_EQ(readU32(rowAt(cache, 1), 1), 0xfeed);
	CHECK_EQ(rowAt(cache, 1)[12], 0);
	CHECK(!cache.isDirty(20) );

	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.stats().lastCommitCopiedInstances, 0);
	CHECK_EQ(cache.uploadRangeCount(), 0);

	InstanceDataUpdate batch[] = {
		{10, row10.data(), 16},
		{30, row30.data(), 16},
	};
	CHECK_STATUS(cache.updateInstances(batch, 2), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.stats().dirtyCount, 2);
	CHECK(cache.isDirty(10) );
	CHECK(cache.isDirty(30) );
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.stats().lastCommitCopiedInstances, 2);

	CHECK_STATUS(cache.updateInstance(999, changed.data(), 16), InstanceDataCacheStatus::NotFound);
	CHECK_STATUS(cache.updateInstance(20, nullptr, 1), InstanceDataCacheStatus::InvalidData);
}

void testRemoval()
{
	InstanceDataCache cache(makeConfig(8) );

	std::map<uint32_t, std::vector<uint8_t> > expected;
	const uint32_t ids[] = {10, 20, 30, 40, 50};
	for (uint32_t index = 0; index < 5; ++index)
	{
		Row16 row = makeRow(ids[index], 100 + index);
		CHECK_STATUS(cache.addInstance(ids[index], row.data(), 16), InstanceDataCacheStatus::Ok);
		expected[ids[index]] = std::vector<uint8_t>(row.begin(), row.end() );
	}
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	checkSortedRows(cache, expected);

	const uint32_t removedSlot = cache.slotForId(30);
	const uint32_t removedVersion = cache.recordForId(30)->version;
	CHECK_STATUS(cache.removeInstance(30), InstanceDataCacheStatus::Ok);
	expected.erase(30);
	CHECK_EQ(cache.lastRemovedSlot(), removedSlot);
	CHECK_EQ(cache.lastRemovedVersion(), removedVersion);
	CHECK_EQ(cache.stats().removed, 1);
	CHECK(cache.validate() );

	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );
	checkSortedRows(cache, expected);
	CHECK_EQ(cache.stats().lastCommitCopiedInstances, 2);

	const uint32_t firstId = 10;
	CHECK_STATUS(cache.removeInstance(firstId), InstanceDataCacheStatus::Ok);
	expected.erase(firstId);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	checkSortedRows(cache, expected);

	CHECK_STATUS(cache.removeInstance(50), InstanceDataCacheStatus::Ok);
	expected.erase(50);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	checkSortedRows(cache, expected);

	CHECK_STATUS(cache.removeInstance(777), InstanceDataCacheStatus::NotFound);
	CHECK_STATUS(cache.removeInstance(777), InstanceDataCacheStatus::NotFound);
	CHECK_EQ(cache.stats().rejected, 2);
}

void testAdditionAndSlotReuse()
{
	InstanceDataCache cache(makeConfig(4) );

	Row16 row10 = makeRow(10, 1);
	Row16 row20 = makeRow(20, 2);
	Row16 row30 = makeRow(30, 3);
	CHECK_STATUS(cache.addInstance(10, row10.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.addInstance(20, row20.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.addInstance(30, row30.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);

	const uint32_t slot10 = cache.slotForId(10);
	const uint32_t slot20 = cache.slotForId(20);
	const uint32_t slot30 = cache.slotForId(30);

	CHECK_STATUS(cache.removeInstance(20), InstanceDataCacheStatus::Ok);
	const uint32_t removedVersion = cache.lastRemovedVersion();
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);

	Row16 row15 = makeRow(15, 0x15);
	CHECK_STATUS(cache.addInstance(15, row15.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.lastAllocatedSlot(), slot20);
	CHECK_EQ(cache.slotForId(15), slot20);
	CHECK_EQ(cache.stats().slotsReused, 1);
	CHECK(cache.recordForId(15)->version > removedVersion);
	CHECK_EQ(cache.slotForId(10), slot10);
	CHECK_EQ(cache.slotForId(30), slot30);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );

	CHECK_EQ(cache.record(0).id, 10);
	CHECK_EQ(cache.record(1).id, 15);
	CHECK_EQ(cache.record(2).id, 30);
	CHECK_EQ(readU32(rowAt(cache, 1), 0), 15);
	CHECK_EQ(readU32(rowAt(cache, 1), 1), 0x15);

	Row16 row5 = makeRow(5, 0x55);
	CHECK_STATUS(cache.addInstance(5, row5.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );
	CHECK_EQ(cache.record(0).id, 5);
	CHECK_EQ(cache.slotForId(10), slot10);
	CHECK_EQ(cache.slotForId(15), slot20);
	CHECK_EQ(cache.slotForId(30), slot30);

	Row16 row40 = makeRow(40, 0x40);
	CHECK_STATUS(cache.addInstance(40, row40.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.record(4).id, 40);
	CHECK(cache.validate(true) );
}

void testDataSizeChanges()
{
	InstanceDataCacheConfig config;
	config.initialCapacity = 4;
	config.stride = 16;
	config.autoGrowStride = true;
	InstanceDataCache cache(config);

	Row16 row10 = makeRow(10, 10);
	Row16 row20 = makeRow(20, 20);
	CHECK_STATUS(cache.addInstance(10, row10.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.addInstance(20, row20.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);

	const uint32_t version10 = cache.recordForId(10)->version;
	const uint32_t version20 = cache.recordForId(20)->version;
	std::array<uint8_t, 24> larger{};
	std::memcpy(larger.data(), row20.data(), row20.size() );
	larger[20] = 0xab;
	larger[21] = 0xcd;
	larger[22] = 0xef;
	larger[23] = 0x12;

	CHECK_STATUS(cache.updateInstance(20, larger.data(), larger.size() ), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.stride(), 32);
	CHECK_EQ(cache.stats().strideChanges, 1);
	CHECK_EQ(cache.stats().dirtyCount, 2);
	CHECK(cache.recordForId(10)->version > version10);
	CHECK(cache.recordForId(20)->version > version20);
	CHECK_EQ(cache.recordForId(20)->size, 24);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );
	CHECK_EQ(readU32(rowAt(cache, 0), 1), 10);
	CHECK_EQ(readU32(rowAt(cache, 1), 1), 20);
	CHECK_EQ(rowAt(cache, 1)[20], 0xab);
	CHECK_EQ(rowAt(cache, 1)[23], 0x12);
	CHECK_EQ(rowAt(cache, 1)[24], 0);

	CHECK_STATUS(cache.updateInstance(10, row10.data(), 8), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.recordForId(10)->size, 8);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK_EQ(rowAt(cache, 0)[8], 0);
	CHECK_EQ(rowAt(cache, 0)[31], 0);

	std::array<uint8_t, 40> largest{};
	for (uint32_t index = 0; index < largest.size(); ++index)
	{
		largest[index] = uint8_t(index + 1);
	}
	CHECK_STATUS(cache.updateInstance(10, largest.data(), largest.size() ), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.stride(), 48);
	CHECK_EQ(cache.stats().strideChanges, 2);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );
	CHECK_EQ(rowAt(cache, 0)[39], 40);

	CHECK_STATUS(cache.setStride(16), InstanceDataCacheStatus::StrideTooSmall);
	CHECK_EQ(cache.stride(), 48);
	CHECK_STATUS(cache.setStride(64), InstanceDataCacheStatus::Ok);
	CHECK_EQ(cache.stride(), 64);
	CHECK_EQ(cache.stats().dirtyCount, 2);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );
	CHECK_EQ(rowAt(cache, 0)[0], 1);
	CHECK_EQ(rowAt(cache, 0)[39], 40);
	CHECK_EQ(readU32(rowAt(cache, 1), 0), 20);

	InstanceDataCacheConfig fixedConfig;
	fixedConfig.initialCapacity = 2;
	fixedConfig.stride = 16;
	fixedConfig.autoGrowStride = false;
	InstanceDataCache fixed(fixedConfig);
	CHECK_STATUS(fixed.addInstance(1, largest.data(), 32), InstanceDataCacheStatus::DataTooLarge);

	Row16 row30 = makeRow(30, 30);
	InstanceDataCache growing(makeConfig(2) );
	CHECK_STATUS(growing.addInstance(1, row10.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(growing.addInstance(2, row20.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK_STATUS(growing.addInstance(3, row30.data(), 16), InstanceDataCacheStatus::Ok);
	CHECK(growing.capacity() >= 3);
	CHECK_STATUS(growing.commit(), InstanceDataCacheStatus::Ok);
	CHECK(growing.validate(true) );
}

void testSparseIdFallback()
{
	InstanceDataCache cache(makeConfig(4) );
	const uint32_t ids[] = {0u, 1000000u, UINT32_MAX - 1u};
	std::map<uint32_t, std::vector<uint8_t> > expected;

	for (uint32_t index = 0; index < 3; ++index)
	{
		Row16 row = makeRow(ids[index], 1000 + index);
		CHECK_STATUS(cache.addInstance(ids[index], row.data(), 16), InstanceDataCacheStatus::Ok);
		expected[ids[index]] = std::vector<uint8_t>(row.begin(), row.end() );
	}
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	checkSortedRows(cache, expected);

	Row16 changed = makeRow(1000000u, 0xabcd, 0x77);
	CHECK_STATUS(cache.updateInstance(1000000u, changed.data(), 12), InstanceDataCacheStatus::Ok);
	expected[1000000u] = std::vector<uint8_t>(changed.begin(), changed.begin() + 12);
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	checkSortedRows(cache, expected);

	CHECK_STATUS(cache.removeInstance(0u), InstanceDataCacheStatus::Ok);
	expected.erase(0u);
	Row16 row5 = makeRow(5u, 0x55, 0x22);
	CHECK_STATUS(cache.addInstance(5u, row5.data(), 16), InstanceDataCacheStatus::Ok);
	expected[5u] = std::vector<uint8_t>(row5.begin(), row5.end() );
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	checkSortedRows(cache, expected);
	CHECK_EQ(cache.record(0).id, 5u);
	CHECK_EQ(cache.record(1).id, 1000000u);
	CHECK_EQ(cache.record(2).id, UINT32_MAX - 1u);
}

class FastRng
{
public:
	explicit FastRng(uint32_t _seed)
		: m_state(_seed != 0 ? _seed : 0x9e3779b9u)
	{
	}

	uint32_t nextU32()
	{
		m_state = m_state * 1664525u + 1013904223u;
		return m_state;
	}

private:
	uint32_t m_state;
};

void testRandomizedDifferential()
{
	InstanceDataCache cache(makeConfig(32, 16, false) );
	std::map<uint32_t, std::vector<uint8_t> > expected;
	FastRng rng(0x72122);

	for (uint32_t step = 0; step < 4000; ++step)
	{
		const uint32_t id = rng.nextU32() % 257u;
		const uint32_t operation = rng.nextU32() % 10u;
		const uint32_t value = step * 17u + id;

		if (operation < 4)
		{
			Row16 row = makeRow(id, value, uint8_t(step) );
			const InstanceDataCacheStatus status = cache.setInstance(id, row.data(), 16);
			CHECK(status == InstanceDataCacheStatus::Ok
				|| status == InstanceDataCacheStatus::AlreadyExists);
			if (status == InstanceDataCacheStatus::Ok
			|| status == InstanceDataCacheStatus::AlreadyExists)
			{
				expected[id] = std::vector<uint8_t>(row.begin(), row.end() );
			}
		}
		else if (operation < 7)
		{
			const InstanceDataCacheStatus status = cache.removeInstance(id);
			CHECK(status == InstanceDataCacheStatus::Ok
				|| status == InstanceDataCacheStatus::NotFound);
			if (status == InstanceDataCacheStatus::Ok)
			{
				expected.erase(id);
			}
		}
		else
		{
			Row16 row = makeRow(id, value, uint8_t(step) );
			const uint32_t size = 1 + (rng.nextU32() % 16u);
			std::vector<uint8_t> partial(row.begin(), row.begin() + ptrdiff_t(size) );
			const InstanceDataCacheStatus status = cache.updateInstance(id, partial.data(), size);
			CHECK(status == InstanceDataCacheStatus::Ok
				|| status == InstanceDataCacheStatus::NotFound);
			if (status == InstanceDataCacheStatus::Ok)
			{
				expected[id] = partial;
			}
		}

		if (step % 23 == 0
		||  step + 1 == 4000)
		{
			CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
			CHECK(cache.validate(true) );
			checkSortedRows(cache, expected);
		}
	}
}

double nowMilliseconds()
{
	using Clock = std::chrono::steady_clock;
	const Clock::duration elapsed = Clock::now().time_since_epoch();
	return std::chrono::duration_cast<std::chrono::duration<double, std::milli> >(elapsed).count();
}

struct Percentiles
{
	double median = 0.0;
	double minimum = 0.0;
	double maximum = 0.0;
};

Percentiles summarize(std::vector<double> _values)
{
	std::sort(_values.begin(), _values.end() );
	const size_t last = _values.size() - 1u;
	return Percentiles{
		_values[last / 2u],
		_values.front(),
		_values.back(),
	};
}

bool runPerformanceBenchmark(bool _requireBudget)
{
	constexpr uint32_t instanceCount = 100000;
	constexpr uint32_t stride = 16;
	constexpr double budgetMilliseconds = 1.0;

	InstanceDataCache cache(makeConfig(instanceCount, stride, false) );

	std::vector<uint8_t> payload(size_t(instanceCount) * stride);
	for (uint32_t instance = 0; instance < instanceCount; ++instance)
	{
		Row16 row = makeRow(instance, instance);
		std::memcpy(payload.data() + size_t(instance) * stride, row.data(), stride);
		CHECK_STATUS(cache.addInstance(instance, row.data(), stride), InstanceDataCacheStatus::Ok);
	}
	CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
	CHECK(cache.validate(true) );

	constexpr uint32_t iterationCount = 21;
	std::vector<double> updateTimes;
	std::vector<double> commitTimes;
	std::vector<double> totalTimes;
	updateTimes.reserve(iterationCount);
	commitTimes.reserve(iterationCount);
	totalTimes.reserve(iterationCount);

	volatile uint64_t checksum = 0;
	std::vector<InstanceDataUpdate> updates(instanceCount);
	for (uint32_t instance = 0; instance < instanceCount; ++instance)
	{
		updates[instance] = InstanceDataUpdate{
			instance,
			payload.data() + size_t(instance) * stride,
			stride,
		};
	}

	for (uint32_t iteration = 0; iteration < iterationCount; ++iteration)
	{
		for (uint32_t instance = 0; instance < instanceCount; ++instance)
		{
			const uint32_t value = instance + iteration * 31u;
			Row16 row = makeRow(instance, value, uint8_t(iteration) );
			std::memcpy(payload.data() + size_t(instance) * stride, row.data(), stride);
		}

		const double updateBegin = nowMilliseconds();
		CHECK_STATUS(cache.updateInstances(updates.data(), instanceCount), InstanceDataCacheStatus::Ok);
		const double commitBegin = nowMilliseconds();
		CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
		const double end = nowMilliseconds();

		updateTimes.push_back(commitBegin - updateBegin);
		commitTimes.push_back(end - commitBegin);
		totalTimes.push_back(end - updateBegin);
		checksum += readU32(rowAt(cache, instanceCount - 1u), 1);
	}

	CHECK_EQ(cache.stats().lastCommitCopiedInstances, instanceCount);
	CHECK_EQ(cache.stats().lastCommitRangeCount, 1);
	CHECK_EQ(checksum != 0, true);

	const Percentiles updatePercentiles = summarize(updateTimes);
	const Percentiles commitPercentiles = summarize(commitTimes);
	const Percentiles totalPercentiles = summarize(totalTimes);

	std::printf("\n[bench] %u instances, stride %u, full dirty frame\n", instanceCount, stride);
	std::printf(
		"%-20s min=%7.4f ms median=%7.4f ms max=%7.4f ms\n"
		, "update only"
		, updatePercentiles.minimum
		, updatePercentiles.median
		, updatePercentiles.maximum
		);
	std::printf(
		"%-20s min=%7.4f ms median=%7.4f ms max=%7.4f ms\n"
		, "commit"
		, commitPercentiles.minimum
		, commitPercentiles.median
		, commitPercentiles.maximum
		);
	std::printf(
		"%-20s min=%7.4f ms median=%7.4f ms max=%7.4f ms\n"
		, "update + commit"
		, totalPercentiles.minimum
		, totalPercentiles.median
		, totalPercentiles.maximum
		);

	constexpr uint32_t sparseCount = 100;
	std::vector<double> sparseTimes;
	for (uint32_t iteration = 0; iteration < 51; ++iteration)
	{
		const double begin = nowMilliseconds();
		for (uint32_t instance = 0; instance < sparseCount; ++instance)
		{
			const uint32_t id = (instance * 997u + iteration) % instanceCount;
			Row16 row = makeRow(id, iteration + instance);
			CHECK_STATUS(cache.updateInstance(id, row.data(), stride), InstanceDataCacheStatus::Ok);
		}
		CHECK_STATUS(cache.commit(), InstanceDataCacheStatus::Ok);
		sparseTimes.push_back(nowMilliseconds() - begin);
	}
	const Percentiles sparsePercentiles = summarize(sparseTimes);
	std::printf(
		"%-20s min=%7.4f ms median=%7.4f ms max=%7.4f ms\n"
		, "sparse 100 rows"
		, sparsePercentiles.minimum
		, sparsePercentiles.median
		, sparsePercentiles.maximum
		);

	const bool budgetPassed = totalPercentiles.median <= budgetMilliseconds;
	std::printf(
		"[bench] 1 ms median update + commit budget: %s (median=%.4f ms)\n"
		, budgetPassed ? "PASS" : "FAIL"
		, totalPercentiles.median
		);

	if (_requireBudget && !budgetPassed)
	{
		++g_failures;
	}

	return budgetPassed;
}

} // namespace

int main(int argc, char** argv)
{
	bool runBenchmark = true;
	bool requirePerformanceBudget = false;

	for (int index = 1; index < argc; ++index)
	{
		if (std::strcmp(argv[index], "--test-only") == 0)
		{
			runBenchmark = false;
		}
		else if (std::strcmp(argv[index], "--require-perf") == 0)
		{
			requirePerformanceBudget = true;
		}
		else
		{
			std::printf("usage: %s [--test-only] [--require-perf]\n", argv[0]);
			return 2;
		}
	}

	testStableSortAndInitialCommit();
	testIncrementalUpdateBeforeCommit();
	testRemoval();
	testAdditionAndSlotReuse();
	testDataSizeChanges();
	testSparseIdFallback();
	testRandomizedDifferential();

	if (g_failures != 0)
	{
		std::printf("\nINSTANCE DATA CACHE CHECK FAILED: %d failure(s)\n", g_failures);
		return 1;
	}

	if (runBenchmark)
	{
		(void)runPerformanceBenchmark(requirePerformanceBudget);
	}

	if (g_failures != 0)
	{
		std::printf("\nINSTANCE DATA CACHE CHECK FAILED: %d failure(s)\n", g_failures);
		return 1;
	}

	std::printf("\nINSTANCE DATA CACHE CHECK PASSED\n");
	return 0;
}
