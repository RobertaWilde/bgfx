#include "render_target_pool.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

namespace render_target_pool
{

namespace
{

constexpr uint32_t kInvalidSlot = 0xFFFFFFFFu;

enum class SlotState : uint8_t
{
	Empty = 0,
	Available,
	Leased,
	Quarantined,
};

struct Slot
{
	RenderTargetDesc desc{};
	NativeRenderTarget native{};

	uint32_t hashNext = kInvalidSlot;
	uint32_t generation = 0;

	uint64_t activeToken = 0;
	uint64_t lastReleasedToken = 0;
	uint64_t lastUseSerial = 0;
	FrameNumber lastFrame = 0;

	SlotState state = SlotState::Empty;
};

uint64_t mixHash(uint64_t _hash, uint64_t _value) noexcept
{
	_hash ^= _value + UINT64_C(0x9e3779b97f4a7c15) + (_hash << 6) + (_hash >> 2);
	return _hash;
}

uint64_t hashDescriptor(const RenderTargetDesc& _desc) noexcept
{
	uint64_t hash = UINT64_C(0xcbf29ce484222325);
	hash = mixHash(hash, _desc.width);
	hash = mixHash(hash, _desc.height);
	hash = mixHash(hash, _desc.format);
	hash = mixHash(hash, _desc.flags);
	hash = mixHash(hash, _desc.samples);
	hash = mixHash(hash, _desc.layers);
	hash = mixHash(hash, _desc.depthStencil ? 1u : 0u);
	return hash;
}

PoolConfig sanitizeConfig(const PoolConfig& _input, uint64_t* _adjustments) noexcept
{
	PoolConfig result = _input;

	auto clampU32 = [&_adjustments](uint32_t& _value, uint32_t _fallback, uint32_t _maximum)
	{
		if (0 == _value)
		{
			_value = _fallback;
			++*_adjustments;
		}
		if (_value > _maximum)
		{
			_value = _maximum;
			++*_adjustments;
		}
	};

	clampU32(result.maxTargets, kDefaultMaxTargets, kHardMaxTargets);
	clampU32(result.maxWidth, kDefaultMaxDimension, kAbsoluteMaxDimension);
	clampU32(result.maxHeight, kDefaultMaxDimension, kAbsoluteMaxDimension);
	clampU32(result.maxLayers, kDefaultMaxLayers, kHardMaxLayers);
	clampU32(result.maxSamples, kDefaultMaxSamples, kHardMaxSamples);

	if (result.framePolicy != FrameReusePolicy::Immediate
	&&  result.framePolicy != FrameReusePolicy::RetireOnFrameAdvance)
	{
		result.framePolicy = FrameReusePolicy::Immediate;
		++*_adjustments;
	}

	return result;
}

void writeMessage(char* _buffer, std::size_t _capacity, const char* _message) noexcept
{
	if (nullptr == _buffer || 0 == _capacity)
	{
		return;
	}

#if defined(_MSC_VER)
	_snprintf_s(_buffer, _capacity, _TRUNCATE, "%s", _message);
#else
	std::snprintf(_buffer, _capacity, "%s", _message);
#endif
}

} // namespace

struct RenderTargetPool::Impl
{
	IRenderTargetBackend& backend;
	PoolConfig config;
	mutable std::mutex mutex;

	std::vector<Slot> slots;
	std::vector<uint32_t> buckets;
	std::vector<uint32_t> freeSlots;

	PoolDiagnostics diagnostics{};

	uint32_t poolId = 0;
	uint64_t nextLeaseSerial = 0;
	uint64_t nextUseSerial = 0;
	uint32_t nextResourceGeneration = 0;
	uint32_t targetCount = 0;
	FrameNumber currentFrame = 0;
	bool shutdown = false;

	Impl(IRenderTargetBackend& _backend, const PoolConfig& _config)
		: backend(_backend)
	{
		static std::atomic<uint32_t> s_poolSequence{0};
		poolId = s_poolSequence.fetch_add(1, std::memory_order_relaxed) + 1;

		config = sanitizeConfig(_config, &diagnostics.configAdjustments);
		diagnostics.configuredCapacity = config.maxTargets;
		diagnostics.hardCapacity = kHardMaxTargets;

		const uint32_t capacity = config.maxTargets;
		slots.resize(capacity);
		freeSlots.reserve(capacity);

		uint32_t bucketCount = 16;
		while (bucketCount < capacity * 2u)
		{
			bucketCount <<= 1;
		}
		buckets.assign(bucketCount, kInvalidSlot);

		for (uint32_t index = 0; index < capacity; ++index)
		{
			freeSlots.push_back(index);
		}
	}

	AcquireResult validateDescriptor(const RenderTargetDesc& _desc) const noexcept
	{
		if (0 == _desc.width
		||  0 == _desc.height
		||  0 == _desc.samples
		||  0 == _desc.layers)
		{
			return AcquireResult::InvalidDescriptor;
		}

		if (_desc.width > config.maxWidth
		||  _desc.height > config.maxHeight
		||  _desc.samples > config.maxSamples
		||  _desc.layers > config.maxLayers)
		{
			return AcquireResult::DimensionTooLarge;
		}

		return AcquireResult::Ok;
	}

	void recordAcquireError(AcquireResult _result, const char* _message) noexcept
	{
		++diagnostics.acquireRejected;
		diagnostics.lastAcquireError = _result;
		writeMessage(diagnostics.lastError, sizeof(diagnostics.lastError), _message);

		if (nullptr != config.errorCallback)
		{
			++diagnostics.errorCallbacks;
			config.errorCallback(config.errorUserData, _result, _message);
		}
	}

	void recordReleaseError(ReleaseResult _result, const char* _message) noexcept
	{
		diagnostics.lastReleaseError = _result;
		writeMessage(diagnostics.lastError, sizeof(diagnostics.lastError), _message);
	}

	uint32_t bucketFor(const RenderTargetDesc& _desc) const noexcept
	{
		return static_cast<uint32_t>(hashDescriptor(_desc) & (buckets.size() - 1));
	}

	void unlinkSlot(uint32_t _slotIndex) noexcept
	{
		Slot& target = slots[_slotIndex];
		const uint32_t bucket = bucketFor(target.desc);
		uint32_t previous = kInvalidSlot;

		for (uint32_t current = buckets[bucket];
			 kInvalidSlot != current;
			 previous = current, current = slots[current].hashNext)
		{
			if (_slotIndex == current)
			{
				if (kInvalidSlot == previous)
				{
					buckets[bucket] = slots[_slotIndex].hashNext;
				}
				else
				{
					slots[previous].hashNext = slots[_slotIndex].hashNext;
				}

				target.hashNext = kInvalidSlot;
				return;
			}
		}
	}

	void resetSlot(uint32_t _slotIndex) noexcept
	{
		slots[_slotIndex] = Slot{};
	}

	void activateLease(uint32_t _slotIndex, Lease& _lease, bool _reused) noexcept
	{
		Slot& slot = slots[_slotIndex];
		const uint64_t leaseSerial = ++nextLeaseSerial & UINT64_C(0xFFFFFFFF);
		const uint64_t token = (static_cast<uint64_t>(poolId) << 32) | leaseSerial;

		slot.state = SlotState::Leased;
		slot.activeToken = token;
		slot.lastUseSerial = ++nextUseSerial;
		slot.lastFrame = currentFrame;

		_lease = Lease{};
		_lease.token = token;
		_lease.slot = _slotIndex;
		_lease.generation = slot.generation;
		_lease.acquireSerial = slot.lastUseSerial;
		_lease.reused = _reused;
		_lease.desc = slot.desc;
		_lease.target = slot.native;
	}
};

RenderTargetPool::RenderTargetPool(IRenderTargetBackend& _backend, const PoolConfig& _config)
	: m_impl(new Impl(_backend, _config))
{
}

RenderTargetPool::~RenderTargetPool()
{
	shutdown();
}

AcquireResult RenderTargetPool::acquire(const RenderTargetDesc& _desc, Lease& _lease) noexcept
{
	_lease = Lease{};
	Impl& impl = *m_impl;
	std::lock_guard<std::mutex> lock(impl.mutex);

	++impl.diagnostics.acquireCalls;

	if (impl.shutdown)
	{
		impl.recordAcquireError(AcquireResult::PoolShutdown, "render target pool is shut down");
		return AcquireResult::PoolShutdown;
	}

	const AcquireResult validation = impl.validateDescriptor(_desc);
	if (AcquireResult::Ok != validation)
	{
		if (AcquireResult::InvalidDescriptor == validation)
		{
			++impl.diagnostics.rejectedInvalidDescriptor;
			impl.recordAcquireError(validation, "invalid render target descriptor");
		}
		else
		{
			++impl.diagnostics.rejectedDimensionTooLarge;
			impl.recordAcquireError(validation, "render target request exceeds configured size or count limits");
		}
		return validation;
	}

	const uint32_t bucket = impl.bucketFor(_desc);
	uint32_t reusableSlot = kInvalidSlot;

	for (uint32_t current = impl.buckets[bucket];
		 kInvalidSlot != current;
		 current = impl.slots[current].hashNext)
	{
		const Slot& candidate = impl.slots[current];
		if (_desc == candidate.desc && SlotState::Available == candidate.state)
		{
			reusableSlot = current;
			break;
		}
	}

	if (kInvalidSlot != reusableSlot)
	{
		++impl.diagnostics.acquireHits;
		impl.activateLease(reusableSlot, _lease, true);
		return AcquireResult::Ok;
	}

	uint32_t slotIndex = kInvalidSlot;
	bool reusedEvictedSlot = false;

	if (!impl.freeSlots.empty())
	{
		slotIndex = impl.freeSlots.back();
		impl.freeSlots.pop_back();
	}
	else if (impl.config.evictIdleTargets)
	{
		uint64_t oldestUse = UINT64_MAX;
		for (uint32_t index = 0; index < impl.slots.size(); ++index)
		{
			const Slot& candidate = impl.slots[index];
			if (SlotState::Available == candidate.state
			&&  candidate.lastUseSerial < oldestUse)
			{
				oldestUse = candidate.lastUseSerial;
				slotIndex = index;
			}
		}

		if (kInvalidSlot != slotIndex)
		{
			impl.unlinkSlot(slotIndex);
			if (impl.slots[slotIndex].native.valid())
			{
				impl.backend.destroy(impl.slots[slotIndex].native);
				++impl.diagnostics.targetsDestroyed;
				--impl.targetCount;
			}
			impl.resetSlot(slotIndex);
			++impl.diagnostics.acquireEvictions;
			reusedEvictedSlot = true;
		}
	}

	if (kInvalidSlot == slotIndex)
	{
		++impl.diagnostics.rejectedCapacity;
		impl.recordAcquireError(AcquireResult::CapacityExceeded, "render target pool reached its hard target limit");
		return AcquireResult::CapacityExceeded;
	}

	char backendMessage[160] = {};
	NativeRenderTarget native{};
	const bool created = impl.backend.create(
		  _desc
		, native
		, backendMessage
		, sizeof(backendMessage)
	);

	if (!created || !native.valid())
	{
		impl.resetSlot(slotIndex);
		impl.freeSlots.push_back(slotIndex);
		++impl.diagnostics.rejectedBackend;
		impl.recordAcquireError(
			  AcquireResult::BackendCreationFailed
			, backendMessage[0] != '\0' ? backendMessage : "backend failed to create render target"
		);
		return AcquireResult::BackendCreationFailed;
	}

	Slot& slot = impl.slots[slotIndex];
	slot.desc = _desc;
	slot.native = native;
	slot.generation = ++impl.nextResourceGeneration;
	slot.hashNext = impl.buckets[bucket];
	impl.buckets[bucket] = slotIndex;

	++impl.targetCount;
	++impl.diagnostics.acquireCreates;

	impl.activateLease(slotIndex, _lease, reusedEvictedSlot);
	return AcquireResult::Ok;
}

ReleaseResult RenderTargetPool::release(const Lease& _lease) noexcept
{
	Impl& impl = *m_impl;
	std::lock_guard<std::mutex> lock(impl.mutex);

	++impl.diagnostics.releaseCalls;

	if (impl.shutdown)
	{
		impl.recordReleaseError(ReleaseResult::PoolShutdown, "render target pool is shut down");
		return ReleaseResult::PoolShutdown;
	}

	if (!_lease.valid()
	||  (_lease.token >> 32) != impl.poolId
	||  _lease.slot >= impl.slots.size())
	{
		++impl.diagnostics.releaseInvalid;
		impl.recordReleaseError(ReleaseResult::InvalidLease, "release request references an unknown or malformed lease");
		return ReleaseResult::InvalidLease;
	}

	Slot& slot = impl.slots[_lease.slot];

	if (0 != slot.activeToken && slot.activeToken == _lease.token)
	{
		slot.activeToken = 0;
		slot.lastReleasedToken = _lease.token;
		slot.lastFrame = impl.currentFrame;
		slot.state = FrameReusePolicy::RetireOnFrameAdvance == impl.config.framePolicy
			? SlotState::Quarantined
			: SlotState::Available;

		++impl.diagnostics.releaseOk;
		impl.diagnostics.lastReleaseError = ReleaseResult::Ok;
		return ReleaseResult::Ok;
	}

	if (slot.lastReleasedToken == _lease.token)
	{
		++impl.diagnostics.releaseDuplicate;
		impl.recordReleaseError(ReleaseResult::DuplicateRelease, "lease was already released");
		return ReleaseResult::DuplicateRelease;
	}

	++impl.diagnostics.releaseInvalid;
	impl.recordReleaseError(ReleaseResult::InvalidLease, "lease token does not match an active pool lease");
	return ReleaseResult::InvalidLease;
}

void RenderTargetPool::beginFrame(FrameNumber _frame) noexcept
{
	Impl& impl = *m_impl;
	std::lock_guard<std::mutex> lock(impl.mutex);

	++impl.diagnostics.frameBegins;
	if (_frame < impl.currentFrame)
	{
		++impl.diagnostics.staleFrameEvents;
		return;
	}

	impl.currentFrame = _frame;
}

void RenderTargetPool::advanceFrame(FrameNumber _completedFrame) noexcept
{
	Impl& impl = *m_impl;
	std::lock_guard<std::mutex> lock(impl.mutex);

	++impl.diagnostics.frameAdvances;
	uint32_t retired = 0;

	for (Slot& slot : impl.slots)
	{
		if (SlotState::Quarantined == slot.state && slot.lastFrame <= _completedFrame)
		{
			slot.state = SlotState::Available;
			++retired;
		}
	}

	impl.diagnostics.quarantineRetirements += retired;
}

void RenderTargetPool::shutdown() noexcept
{
	Impl& impl = *m_impl;
	std::lock_guard<std::mutex> lock(impl.mutex);

	if (impl.shutdown)
	{
		return;
	}

	impl.shutdown = true;

	for (Slot& slot : impl.slots)
	{
		if (SlotState::Empty != slot.state && slot.native.valid())
		{
			impl.backend.destroy(slot.native);
			++impl.diagnostics.targetsDestroyed;
		}
		slot = Slot{};
	}

	std::fill(impl.buckets.begin(), impl.buckets.end(), kInvalidSlot);
	impl.freeSlots.clear();
	for (uint32_t index = 0; index < impl.slots.size(); ++index)
	{
		impl.freeSlots.push_back(index);
	}

	impl.targetCount = 0;
}

PoolDiagnostics RenderTargetPool::diagnostics() const
{
	const Impl& impl = *m_impl;
	std::lock_guard<std::mutex> lock(impl.mutex);

	PoolDiagnostics result = impl.diagnostics;
	result.configuredCapacity = impl.config.maxTargets;
	result.hardCapacity = kHardMaxTargets;
	result.slotCount = static_cast<uint32_t>(impl.slots.size());
	result.targetCount = impl.targetCount;

	for (const Slot& slot : impl.slots)
	{
		switch (slot.state)
		{
		case SlotState::Leased:
			++result.leasedCount;
			break;
		case SlotState::Available:
			++result.availableCount;
			break;
		case SlotState::Quarantined:
			++result.quarantinedCount;
			break;
		case SlotState::Empty:
			break;
		}
	}

	return result;
}

uint32_t RenderTargetPool::capacity() const noexcept
{
	return m_impl->config.maxTargets;
}

uint32_t RenderTargetPool::targetCount() const noexcept
{
	const Impl& impl = *m_impl;
	std::lock_guard<std::mutex> lock(impl.mutex);
	return impl.targetCount;
}

const char* RenderTargetPool::acquireResultName(AcquireResult _result) noexcept
{
	switch (_result)
	{
	case AcquireResult::Ok:
		return "Ok";
	case AcquireResult::InvalidDescriptor:
		return "InvalidDescriptor";
	case AcquireResult::DimensionTooLarge:
		return "DimensionTooLarge";
	case AcquireResult::CapacityExceeded:
		return "CapacityExceeded";
	case AcquireResult::BackendCreationFailed:
		return "BackendCreationFailed";
	case AcquireResult::PoolShutdown:
		return "PoolShutdown";
	}
	return "Unknown";
}

const char* RenderTargetPool::releaseResultName(ReleaseResult _result) noexcept
{
	switch (_result)
	{
	case ReleaseResult::Ok:
		return "Ok";
	case ReleaseResult::InvalidLease:
		return "InvalidLease";
	case ReleaseResult::DuplicateRelease:
		return "DuplicateRelease";
	case ReleaseResult::PoolShutdown:
		return "PoolShutdown";
	}
	return "Unknown";
}

} // namespace render_target_pool
