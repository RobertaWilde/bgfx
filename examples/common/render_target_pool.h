#ifndef RENDER_TARGET_POOL_H_HEADER_GUARD
#define RENDER_TARGET_POOL_H_HEADER_GUARD

#include <cstddef>
#include <cstdint>
#include <memory>

namespace render_target_pool
{

inline constexpr uint32_t kDefaultMaxTargets = 64;
inline constexpr uint32_t kHardMaxTargets = 1024;
inline constexpr uint32_t kDefaultMaxDimension = 65535;
inline constexpr uint32_t kAbsoluteMaxDimension = 1u << 20;
inline constexpr uint32_t kDefaultMaxLayers = 2048;
inline constexpr uint32_t kHardMaxLayers = 4096;
inline constexpr uint32_t kDefaultMaxSamples = 16;
inline constexpr uint32_t kHardMaxSamples = 64;

using FrameNumber = uint64_t;

struct RenderTargetDesc
{
	uint32_t width = 0;
	uint32_t height = 0;

	/// Backend-specific format value. For bgfx this is bgfx::TextureFormat::Enum.
	uint32_t format = 0;

	/// Backend-specific texture/frame-buffer flags. For bgfx this is BGFX_TEXTURE_*.
	uint64_t flags = 0;

	uint32_t samples = 1;
	uint32_t layers = 1;
	bool depthStencil = false;

	bool operator==(const RenderTargetDesc& _other) const noexcept
	{
		return width == _other.width
			&& height == _other.height
			&& format == _other.format
			&& flags == _other.flags
			&& samples == _other.samples
			&& layers == _other.layers
			&& depthStencil == _other.depthStencil
			;
	}

	bool operator!=(const RenderTargetDesc& _other) const noexcept
	{
		return !(*this == _other);
	}
};

struct NativeRenderTarget
{
	/// Opaque backend handle. Zero means invalid.
	uint64_t value = 0;

	bool valid() const noexcept
	{
		return value != 0;
	}
};

enum class AcquireResult : uint8_t
{
	Ok = 0,
	InvalidDescriptor,
	DimensionTooLarge,
	CapacityExceeded,
	BackendCreationFailed,
	PoolShutdown,
};

enum class ReleaseResult : uint8_t
{
	Ok = 0,
	InvalidLease,
	DuplicateRelease,
	PoolShutdown,
};

/// Controls when a released target may be selected again.
enum class FrameReusePolicy : uint8_t
{
	/// A released lease is immediately reusable. Use with an ordered command
	/// queue such as bgfx's per-frame submission path, or when the caller adds
	/// its own GPU/fence ordering before reuse.
	Immediate = 0,

	/// Released targets stay quarantined until advanceFrame(completedFrame)
	/// reports that all work through that frame has completed.
	RetireOnFrameAdvance = 1,
};

struct PoolConfig
{
	/// Requested maximum number of live pool targets. Zero selects the default.
	/// The effective value is always clamped to kHardMaxTargets.
	uint32_t maxTargets = kDefaultMaxTargets;

	/// Descriptor dimension limits. Zero selects the defaults.
	uint32_t maxWidth = kDefaultMaxDimension;
	uint32_t maxHeight = kDefaultMaxDimension;
	uint32_t maxLayers = kDefaultMaxLayers;
	uint32_t maxSamples = kDefaultMaxSamples;

	FrameReusePolicy framePolicy = FrameReusePolicy::Immediate;

	/// When true, an idle target with a different exact descriptor may be
	/// destroyed and replaced to keep the total target count at the hard cap.
	bool evictIdleTargets = true;

	/// Optional synchronous diagnostic callback. It is invoked while pool state
	/// is locked; the callback must not call back into the pool.
	using ErrorCallback = void (*)(void* _userData, AcquireResult _result, const char* _message) noexcept;
	ErrorCallback errorCallback = nullptr;
	void* errorUserData = nullptr;
};

struct Lease
{
	/// Process-wide unique lease token. Zero is never a valid token.
	uint64_t token = 0;

	/// Internal fixed slot index and resource generation. Used for validation.
	uint32_t slot = 0xFFFFFFFFu;
	uint32_t generation = 0;

	/// Monotonic acquisition serial number.
	uint64_t acquireSerial = 0;

	/// True when this lease selected an existing safe target.
	bool reused = false;

	RenderTargetDesc desc{};
	NativeRenderTarget target{};

	bool valid() const noexcept
	{
		return token != 0 && slot != 0xFFFFFFFFu;
	}
};

struct PoolDiagnostics
{
	uint64_t acquireCalls = 0;
	uint64_t acquireHits = 0;
	uint64_t acquireCreates = 0;
	uint64_t acquireEvictions = 0;
	uint64_t acquireRejected = 0;
	uint64_t rejectedInvalidDescriptor = 0;
	uint64_t rejectedDimensionTooLarge = 0;
	uint64_t rejectedCapacity = 0;
	uint64_t rejectedBackend = 0;
	uint64_t configAdjustments = 0;

	uint64_t releaseCalls = 0;
	uint64_t releaseOk = 0;
	uint64_t releaseInvalid = 0;
	uint64_t releaseDuplicate = 0;

	uint64_t frameBegins = 0;
	uint64_t frameAdvances = 0;
	uint64_t staleFrameEvents = 0;
	uint64_t quarantineRetirements = 0;

	uint64_t targetsDestroyed = 0;
	uint64_t errorCallbacks = 0;

	uint32_t configuredCapacity = 0;
	uint32_t hardCapacity = kHardMaxTargets;
	uint32_t slotCount = 0;
	uint32_t targetCount = 0;
	uint32_t leasedCount = 0;
	uint32_t availableCount = 0;
	uint32_t quarantinedCount = 0;

	AcquireResult lastAcquireError = AcquireResult::Ok;
	ReleaseResult lastReleaseError = ReleaseResult::Ok;
	char lastError[160] = {};
};

/// Backend adapter implemented by the renderer or by a test/mock.
///
/// The pool owns slot policy and lease validation. The backend owns the actual
/// graphics resource and must treat NativeRenderTarget::value as opaque.
class IRenderTargetBackend
{
public:
	virtual ~IRenderTargetBackend() = default;

	virtual bool create(
		  const RenderTargetDesc& _desc
		, NativeRenderTarget& _target
		, char* _errorMessage
		, std::size_t _errorCapacity
	) noexcept = 0;

	virtual void destroy(NativeRenderTarget _target) noexcept = 0;
};

/// Thread-safe bounded render-target pool.
///
/// Correctness rules:
/// - Exact descriptor equality includes size, format, flags, samples, layers
///   and depth/stencil role; a resize therefore never aliases an old target.
/// - A slot is exclusively leased until release() validates its token. A live
///   lease is never handed to another acquirer.
/// - Forged, stale or duplicated release tokens are rejected and counted.
/// - The number of backend targets never exceeds PoolConfig::maxTargets, which
///   is itself clamped to kHardMaxTargets.
/// - All public state transitions are serialized by one mutex; concurrent
///   acquisition cannot insert the same slot twice.
class RenderTargetPool
{
public:
	RenderTargetPool(IRenderTargetBackend& _backend, const PoolConfig& _config = PoolConfig{});
	~RenderTargetPool();

	RenderTargetPool(const RenderTargetPool&) = delete;
	RenderTargetPool& operator=(const RenderTargetPool&) = delete;

	/// Acquires an exclusive lease. On failure @p _lease is reset and the
	/// reason is available through diagnostics/error callback.
	AcquireResult acquire(const RenderTargetDesc& _desc, Lease& _lease) noexcept;

	/// Validates and releases a lease. Safe to call concurrently with other
	/// releases; copying a Lease and releasing each copy yields one success and
	/// duplicate/invalid results for the rest.
	ReleaseResult release(const Lease& _lease) noexcept;

	/// Sets the logical frame associated with subsequently acquired leases.
	/// Frame numbers should be monotonic.
	void beginFrame(FrameNumber _frame) noexcept;

	/// Makes quarantined targets whose last used frame is <= @p _completedFrame
	/// available again. Call this from a GPU-fence completion or after the
	/// backend guarantees that frame's resources are no longer in use.
	void advanceFrame(FrameNumber _completedFrame) noexcept;

	/// Destroys all pool targets and invalidates all outstanding leases.
	void shutdown() noexcept;

	PoolDiagnostics diagnostics() const;

	uint32_t capacity() const noexcept;
	uint32_t targetCount() const noexcept;

	static const char* acquireResultName(AcquireResult _result) noexcept;
	static const char* releaseResultName(ReleaseResult _result) noexcept;

private:
	struct Impl;
	std::unique_ptr<Impl> m_impl;
};

/// RAII helper for a lease. The pool must outlive the guard.
class LeaseGuard
{
public:
	LeaseGuard(RenderTargetPool& _pool, const Lease& _lease) noexcept
		: m_pool(_pool)
		, m_lease(_lease)
	{
	}

	~LeaseGuard()
	{
		m_pool.release(m_lease);
	}

	LeaseGuard(const LeaseGuard&) = delete;
	LeaseGuard& operator=(const LeaseGuard&) = delete;

	const Lease& lease() const noexcept
	{
		return m_lease;
	}

private:
	RenderTargetPool& m_pool;
	Lease m_lease;
};

} // namespace render_target_pool

#endif // RENDER_TARGET_POOL_H_HEADER_GUARD
