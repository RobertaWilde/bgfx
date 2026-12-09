#include "background_transform.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace background_transform
{
namespace
{

constexpr double kPi = 3.14159265358979323846264338327950288;
constexpr float kSafeFovMinimumDegrees = 0.01f;
constexpr float kSafeFovMaximumDegrees = 179.9f;
constexpr float kSafeAspectMinimum = 1.0e-4f;
constexpr float kSafeAspectMaximum = 1.0e4f;
constexpr float kSafeNearMinimum = 1.0e-4f;
constexpr float kSafeNearMaximum = 1.0e6f;
constexpr float kSafeFarMaximum = 1.0e9f;

bool isFiniteFloat(float value)
{
	return std::isfinite(value) != 0;
}

uint32_t floatBits(float value)
{
	uint32_t bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	return bits;
}

float clampFloat(float value, float minimum, float maximum)
{
	return std::max(minimum, std::min(maximum, value));
}

struct CacheKey
{
	uint32_t cameraId = 0;
	uint32_t quaternionBits[4] = {};
	uint32_t scaleBits[3] = {};
	uint32_t fovBits = 0;
	uint32_t aspectBits = 0;
	uint32_t nearBits = 0;
	uint32_t farBits = 0;
	uint32_t homogeneousDepth = 1;

	bool operator==(const CacheKey& other) const
	{
		if (cameraId != other.cameraId
		|| fovBits != other.fovBits
		|| aspectBits != other.aspectBits
		|| nearBits != other.nearBits
		|| farBits != other.farBits
		|| homogeneousDepth != other.homogeneousDepth)
		{
			return false;
		}

		for (uint32_t ii = 0; ii < 4; ++ii)
		{
			if (quaternionBits[ii] != other.quaternionBits[ii])
			{
				return false;
			}
		}

		for (uint32_t ii = 0; ii < 3; ++ii)
		{
			if (scaleBits[ii] != other.scaleBits[ii])
			{
				return false;
			}
		}

		return true;
	}
};

struct Geometry
{
	float matrix[16] = {};
	float projection[16] = {};
	float scale[3] = { 1.0f, 1.0f, 1.0f };
};

struct CacheSlot
{
	CacheKey key;
	Geometry geometry;
	bool occupied = false;
	uint64_t usedAt = 0;
};

uint64_t mixHash(uint64_t hash, uint32_t value)
{
	hash ^= static_cast<uint64_t>(value) + UINT64_C(0x9e3779b97f4a7c15)
		+ (hash << 6) + (hash >> 2);
	return hash;
}

uint64_t hashCacheKey(const CacheKey& key)
{
	uint64_t hash = UINT64_C(0xcbf29ce484222325);
	hash = mixHash(hash, key.cameraId);
	for (uint32_t value : key.quaternionBits)
	{
		hash = mixHash(hash, value);
	}
	for (uint32_t value : key.scaleBits)
	{
		hash = mixHash(hash, value);
	}
	hash = mixHash(hash, key.fovBits);
	hash = mixHash(hash, key.aspectBits);
	hash = mixHash(hash, key.nearBits);
	hash = mixHash(hash, key.farBits);
	hash = mixHash(hash, key.homogeneousDepth);
	return hash;
}

void setWarning(BackgroundTransformComponent::Diagnostics& diagnostics, const char* message)
{
	std::snprintf(diagnostics.lastWarning, sizeof(diagnostics.lastWarning), "%s", message);
}

void writeQuaternionMatrixFast(const float quaternion[4], float matrix[16])
{
	const float x = quaternion[0];
	const float y = quaternion[1];
	const float z = quaternion[2];
	const float w = quaternion[3];

	const float x2 = x + x;
	const float y2 = y + y;
	const float z2 = z + z;
	const float x2x = x2 * x;
	const float x2y = x2 * y;
	const float x2z = x2 * z;
	const float x2w = x2 * w;
	const float y2y = y2 * y;
	const float y2z = y2 * z;
	const float y2w = y2 * w;
	const float z2z = z2 * z;
	const float z2w = z2 * w;

	matrix[0] = 1.0f - (y2y + z2z);
	matrix[1] = x2y - z2w;
	matrix[2] = x2z + y2w;
	matrix[3] = 0.0f;
	matrix[4] = x2y + z2w;
	matrix[5] = 1.0f - (x2x + z2z);
	matrix[6] = y2z - x2w;
	matrix[7] = 0.0f;
	matrix[8] = x2z - y2w;
	matrix[9] = y2z + x2w;
	matrix[10] = 1.0f - (x2x + y2y);
	matrix[11] = 0.0f;
	matrix[12] = 0.0f;
	matrix[13] = 0.0f;
	matrix[14] = 0.0f;
	matrix[15] = 1.0f;
}

void writePerspectiveMatrixFast(
	  float matrix[16]
	, float fovYDegrees
	, float aspect
	, float nearPlane
	, float farPlane
	, bool homogeneousDepth
)
{
	const float fovRadians = fovYDegrees * static_cast<float>(kPi / 180.0);
	const float height = 1.0f / std::tan(fovRadians * 0.5f);
	const float width = height / aspect;
	const float range = farPlane - nearPlane;
	const float depthScale = homogeneousDepth
		? (farPlane + nearPlane) / range
		: farPlane / range;
	const float depthOffset = homogeneousDepth
		? 2.0f * farPlane * nearPlane / range
		: nearPlane * depthScale;

	std::memset(matrix, 0, sizeof(float) * 16);
	matrix[0] = width;
	matrix[5] = height;
	matrix[10] = -depthScale;
	matrix[11] = -1.0f;
	matrix[14] = -depthOffset;
}

} // namespace

struct BackgroundTransformComponent::Impl
{
	std::mutex mutex;
	std::vector<CacheSlot> cache;
	uint64_t cacheClock = 0;
	uint32_t activeCameraId = 0;
	float lastValidQuaternion[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	Output lastOutput;
	Diagnostics diagnostics;
	uint32_t projectionKey[5] = {};
	float cachedProjection[16] = {};
	bool projectionCacheValid = false;
};

BackgroundTransformComponent::BackgroundTransformComponent(uint32_t cacheCapacity)
	: m_impl(new Impl())
{
	const uint32_t capacity = cacheCapacity == 0
		? kDefaultCacheCapacity
		: std::min(cacheCapacity, kMaxCacheCapacity);

	m_impl->cache.resize(capacity);
	m_impl->diagnostics.cacheCapacity = capacity;

	setIdentity(m_impl->lastOutput.matrix);
	setIdentity(m_impl->lastOutput.projection);
}

BackgroundTransformComponent::~BackgroundTransformComponent()
{
	delete m_impl;
}

void BackgroundTransformComponent::setIdentity(float matrix[16])
{
	if (matrix == nullptr)
	{
		return;
	}

	std::memset(matrix, 0, sizeof(float) * 16);
	matrix[0] = 1.0f;
	matrix[5] = 1.0f;
	matrix[10] = 1.0f;
	matrix[15] = 1.0f;
}

void BackgroundTransformComponent::setScaleMatrix(const float scale[3], float matrix[16])
{
	if (scale == nullptr || matrix == nullptr)
	{
		return;
	}

	std::memset(matrix, 0, sizeof(float) * 16);
	matrix[0] = scale[0];
	matrix[5] = scale[1];
	matrix[10] = scale[2];
	matrix[15] = 1.0f;
}

void BackgroundTransformComponent::quaternionToMatrix(const float quaternion[4], float matrix[16])
{
	if (quaternion == nullptr || matrix == nullptr)
	{
		return;
	}

	for (uint32_t ii = 0; ii < 4; ++ii)
	{
		if (!isFiniteFloat(quaternion[ii]))
		{
			setIdentity(matrix);
			return;
		}
	}

	const double qx = static_cast<double>(quaternion[0]);
	const double qy = static_cast<double>(quaternion[1]);
	const double qz = static_cast<double>(quaternion[2]);
	const double qw = static_cast<double>(quaternion[3]);
	const double normSquared = qx * qx + qy * qy + qz * qz + qw * qw;

	if (!(normSquared > 0.0) || !std::isfinite(normSquared))
	{
		setIdentity(matrix);
		return;
	}

	const double inverseNorm = 1.0 / std::sqrt(normSquared);
	const float x = static_cast<float>(qx * inverseNorm);
	const float y = static_cast<float>(qy * inverseNorm);
	const float z = static_cast<float>(qz * inverseNorm);
	const float w = static_cast<float>(qw * inverseNorm);

	const float x2 = x + x;
	const float y2 = y + y;
	const float z2 = z + z;
	const float x2x = x2 * x;
	const float x2y = x2 * y;
	const float x2z = x2 * z;
	const float x2w = x2 * w;
	const float y2y = y2 * y;
	const float y2z = y2 * z;
	const float y2w = y2 * w;
	const float z2z = z2 * z;
	const float z2w = z2 * w;

	matrix[0] = 1.0f - (y2y + z2z);
	matrix[1] = x2y - z2w;
	matrix[2] = x2z + y2w;
	matrix[3] = 0.0f;

	matrix[4] = x2y + z2w;
	matrix[5] = 1.0f - (x2x + z2z);
	matrix[6] = y2z - x2w;
	matrix[7] = 0.0f;

	matrix[8] = x2z - y2w;
	matrix[9] = y2z + x2w;
	matrix[10] = 1.0f - (x2x + y2y);
	matrix[11] = 0.0f;

	matrix[12] = 0.0f;
	matrix[13] = 0.0f;
	matrix[14] = 0.0f;
	matrix[15] = 1.0f;
}

void BackgroundTransformComponent::perspectiveMatrix(
	  float matrix[16]
	, float fovYDegrees
	, float aspect
	, float nearPlane
	, float farPlane
	, bool homogeneousDepth
)
{
	if (matrix == nullptr)
	{
		return;
	}

	setIdentity(matrix);

	if (!isFiniteFloat(fovYDegrees) || fovYDegrees <= 0.0f
	|| !isFiniteFloat(aspect) || aspect <= 0.0f
	|| !isFiniteFloat(nearPlane) || nearPlane <= 0.0f
	|| !isFiniteFloat(farPlane) || farPlane <= nearPlane)
	{
		return;
	}

	const float safeFov = clampFloat(fovYDegrees, kSafeFovMinimumDegrees, kSafeFovMaximumDegrees);
	const float safeAspect = clampFloat(aspect, kSafeAspectMinimum, kSafeAspectMaximum);
	const float safeNear = clampFloat(nearPlane, kSafeNearMinimum, kSafeNearMaximum);
	const float safeFar = std::min(farPlane, kSafeFarMaximum);
	const float range = safeFar - safeNear;

	if (!(range > 0.0f) || !isFiniteFloat(range))
	{
		return;
	}

	const float fovRadians = safeFov * static_cast<float>(kPi / 180.0);
	const float height = 1.0f / std::tan(fovRadians * 0.5f);
	const float width = height / safeAspect;
	const float depthScale = homogeneousDepth
		? (safeFar + safeNear) / range
		: safeFar / range;
	const float depthOffset = homogeneousDepth
		? 2.0f * safeFar * safeNear / range
		: safeNear * depthScale;

	std::memset(matrix, 0, sizeof(float) * 16);
	matrix[0] = width;
	matrix[5] = height;
	matrix[10] = -depthScale;
	matrix[11] = -1.0f;
	matrix[14] = -depthOffset;
}

void BackgroundTransformComponent::multiplyMatrix(
	  const float a[16]
	, const float b[16]
	, float result[16]
)
{
	if (a == nullptr || b == nullptr || result == nullptr)
	{
		return;
	}

	float product[16];
	for (uint32_t row = 0; row < 4; ++row)
	{
		const uint32_t offset = row * 4;
		product[offset + 0] = a[offset + 0] * b[0]
			+ a[offset + 1] * b[4]
			+ a[offset + 2] * b[8]
			+ a[offset + 3] * b[12];
		product[offset + 1] = a[offset + 0] * b[1]
			+ a[offset + 1] * b[5]
			+ a[offset + 2] * b[9]
			+ a[offset + 3] * b[13];
		product[offset + 2] = a[offset + 0] * b[2]
			+ a[offset + 1] * b[6]
			+ a[offset + 2] * b[10]
			+ a[offset + 3] * b[14];
		product[offset + 3] = a[offset + 0] * b[3]
			+ a[offset + 1] * b[7]
			+ a[offset + 2] * b[11]
			+ a[offset + 3] * b[15];
	}

	std::memcpy(result, product, sizeof(product));
}

bool BackgroundTransformComponent::update(const Input& input, Output& output) noexcept
{
	std::lock_guard<std::mutex> lock(m_impl->mutex);
	Impl& impl = *m_impl;
	Diagnostics& diagnostics = impl.diagnostics;

	++diagnostics.frames;

	Output& result = output;
	result.cameraId = input.cameraId;
	uint32_t flags = FlagNone;

	if (input.cameraId != impl.activeCameraId)
	{
		impl.activeCameraId = input.cameraId;
		++diagnostics.cameraSwitches;
		flags |= FlagCameraSwitched;
	}

	float canonicalQuaternion[4] = {
		impl.lastValidQuaternion[0]
		, impl.lastValidQuaternion[1]
		, impl.lastValidQuaternion[2]
		, impl.lastValidQuaternion[3]
	};

	bool quaternionValid = true;
	for (uint32_t ii = 0; ii < 4; ++ii)
	{
		if (!isFiniteFloat(input.quaternion[ii]))
		{
			quaternionValid = false;
			break;
		}
	}

	if (quaternionValid)
	{
		const double qx = static_cast<double>(input.quaternion[0]);
		const double qy = static_cast<double>(input.quaternion[1]);
		const double qz = static_cast<double>(input.quaternion[2]);
		const double qw = static_cast<double>(input.quaternion[3]);
		const double normSquared = qx * qx + qy * qy + qz * qz + qw * qw;

		if (!(normSquared > 0.0) || !std::isfinite(normSquared))
		{
			quaternionValid = false;
		}
		else
		{
			const double inverseNorm = 1.0 / std::sqrt(normSquared);
			canonicalQuaternion[0] = static_cast<float>(qx * inverseNorm);
			canonicalQuaternion[1] = static_cast<float>(qy * inverseNorm);
			canonicalQuaternion[2] = static_cast<float>(qz * inverseNorm);
			canonicalQuaternion[3] = static_cast<float>(qw * inverseNorm);

			for (float component : canonicalQuaternion)
			{
				if (!isFiniteFloat(component))
				{
					quaternionValid = false;
					break;
				}
			}
		}
	}

	if (quaternionValid)
	{
		std::memcpy(impl.lastValidQuaternion, canonicalQuaternion, sizeof(canonicalQuaternion));
	}
	else
	{
		flags |= FlagInvalidQuaternion | FlagFallbackLastValid | FlagDegraded;
		++diagnostics.invalidQuaternions;
		++diagnostics.fallbackFrames;
		setWarning(diagnostics, "invalid quaternion; using last valid orientation");
	}

	float canonicalScale[3] = { 1.0f, 1.0f, 1.0f };
	bool scaleInvalid = false;
	bool scaleClamped = false;

	for (uint32_t ii = 0; ii < 3; ++ii)
	{
		const float value = input.scale[ii];
		if (!isFiniteFloat(value) || value == 0.0f)
		{
			canonicalScale[ii] = 1.0f;
			scaleInvalid = true;
			++diagnostics.invalidScales;
		}
		else
		{
			const double magnitude = std::fabs(static_cast<double>(value));
			const double safeMagnitude = std::max(
				static_cast<double>(kMinScaleMagnitude)
				, std::min(magnitude, static_cast<double>(kMaxScaleMagnitude))
			);

			if (safeMagnitude != magnitude)
			{
				scaleClamped = true;
				++diagnostics.clampedScales;
			}

			canonicalScale[ii] = static_cast<float>(std::copysign(safeMagnitude, value));
		}
	}

	if (scaleInvalid)
	{
		flags |= FlagInvalidScale | FlagDegraded;
		setWarning(diagnostics, "invalid scale; using safe unit scale");
	}
	if (scaleClamped)
	{
		flags |= FlagScaleClamped | FlagDegraded;
		if (!scaleInvalid)
		{
			setWarning(diagnostics, "scale clamped to supported range");
		}
	}

	float safeFov = input.fovYDegrees;
	bool fovInvalid = false;
	bool fovClamped = false;

	if (!isFiniteFloat(input.fovYDegrees) || input.fovYDegrees <= 0.0f)
	{
		safeFov = kDefaultFovYDegrees;
		fovInvalid = true;
	}
	else
	{
		const float clampedFov = clampFloat(
			input.fovYDegrees
			, kSafeFovMinimumDegrees
			, kSafeFovMaximumDegrees
		);
		if (clampedFov != input.fovYDegrees)
		{
			safeFov = clampedFov;
			fovClamped = true;
		}
	}

	if (fovInvalid)
	{
		flags |= FlagInvalidFov | FlagDegraded;
		++diagnostics.invalidFovs;
		setWarning(diagnostics, "invalid FOV; using 60 degree default");
	}
	if (fovClamped)
	{
		flags |= FlagFovClamped | FlagDegraded;
		++diagnostics.clampedFovs;
		if (!fovInvalid)
		{
			setWarning(diagnostics, "FOV clamped to safe range");
		}
	}

	float safeAspect = input.aspect;
	bool aspectInvalid = false;
	bool aspectClamped = false;

	if (!isFiniteFloat(input.aspect) || input.aspect <= 0.0f)
	{
		safeAspect = kDefaultAspect;
		aspectInvalid = true;
	}
	else
	{
		const float clampedAspect = clampFloat(
			input.aspect
			, kSafeAspectMinimum
			, kSafeAspectMaximum
		);
		if (clampedAspect != input.aspect)
		{
			safeAspect = clampedAspect;
			aspectClamped = true;
		}
	}

	if (aspectInvalid)
	{
		flags |= FlagInvalidAspect | FlagDegraded;
		++diagnostics.invalidAspects;
		setWarning(diagnostics, "invalid aspect; using 16:9 default");
	}
	if (aspectClamped)
	{
		flags |= FlagAspectClamped | FlagDegraded;
		++diagnostics.clampedAspects;
		if (!aspectInvalid)
		{
			setWarning(diagnostics, "aspect clamped to safe range");
		}
	}

	float safeNear = input.nearPlane;
	float safeFar = input.farPlane;
	bool projectionInvalid = false;

	if (!isFiniteFloat(input.nearPlane) || input.nearPlane <= 0.0f)
	{
		safeNear = 0.1f;
		projectionInvalid = true;
	}
	else
	{
		safeNear = clampFloat(input.nearPlane, kSafeNearMinimum, kSafeNearMaximum);
	}

	if (!isFiniteFloat(input.farPlane) || input.farPlane <= safeNear)
	{
		safeFar = 2000.0f;
		if (safeFar <= safeNear)
		{
			safeFar = safeNear * 2.0f + 1.0f;
		}
		projectionInvalid = true;
	}
	else
	{
		safeFar = std::min(input.farPlane, kSafeFarMaximum);
		if (safeFar <= safeNear)
		{
			safeFar = safeNear + 1.0f;
		}
	}

	if (projectionInvalid)
	{
		flags |= FlagInvalidProjection | FlagDegraded;
		++diagnostics.invalidProjections;
		setWarning(diagnostics, "invalid near/far plane; using safe projection");
	}

	CacheKey key{};
	key.cameraId = input.cameraId;
	std::memcpy(key.quaternionBits, canonicalQuaternion, sizeof(canonicalQuaternion));
	std::memcpy(key.scaleBits, canonicalScale, sizeof(canonicalScale));
	key.fovBits = floatBits(safeFov);
	key.aspectBits = floatBits(safeAspect);
	key.nearBits = floatBits(safeNear);
	key.farBits = floatBits(safeFar);
	key.homogeneousDepth = input.homogeneousDepth != 0 ? 1u : 0u;

	const uint32_t projectionKey[5] = {
		key.fovBits
		, key.aspectBits
		, key.nearBits
		, key.farBits
		, key.homogeneousDepth
	};
	float projectionMatrix[16];
	if (impl.projectionCacheValid
		&& std::memcmp(impl.projectionKey, projectionKey, sizeof(projectionKey)) == 0)
	{
		std::memcpy(projectionMatrix, impl.cachedProjection, sizeof(projectionMatrix));
	}
	else
	{
		writePerspectiveMatrixFast(
			projectionMatrix
			, safeFov
			, safeAspect
			, safeNear
			, safeFar
			, input.homogeneousDepth != 0
		);
		std::memcpy(impl.cachedProjection, projectionMatrix, sizeof(projectionMatrix));
		std::memcpy(impl.projectionKey, projectionKey, sizeof(projectionKey));
		impl.projectionCacheValid = true;
	}

	const size_t cacheIndex = static_cast<size_t>(hashCacheKey(key) % impl.cache.size());
	CacheSlot& slot = impl.cache[cacheIndex];
	const Geometry* geometry = nullptr;

	if (slot.occupied && slot.key == key)
	{
		++diagnostics.cacheHits;
		slot.usedAt = ++impl.cacheClock;
		geometry = &slot.geometry;
		flags |= FlagCacheHit;
	}
	else
	{
		slot.geometry.scale[0] = canonicalScale[0];
		slot.geometry.scale[1] = canonicalScale[1];
		slot.geometry.scale[2] = canonicalScale[2];

		writeQuaternionMatrixFast(canonicalQuaternion, slot.geometry.matrix);
		std::memcpy(slot.geometry.projection, projectionMatrix, sizeof(projectionMatrix));

		if (slot.occupied)
		{
			++diagnostics.cacheOverwrites;
		}
		++diagnostics.cacheMisses;

		slot.key = key;
		slot.occupied = true;
		slot.usedAt = ++impl.cacheClock;
		geometry = &slot.geometry;
	}

	std::memcpy(result.matrix, geometry->matrix, sizeof(result.matrix));
	std::memcpy(result.projection, geometry->projection, sizeof(result.projection));
	std::memcpy(result.scale, geometry->scale, sizeof(result.scale));

	result.safeFovYDegrees = safeFov;
	result.safeAspect = safeAspect;
	result.safeNearPlane = safeNear;
	result.safeFarPlane = safeFar;
	result.flags = flags;
	result.valid = (flags & (
		FlagInvalidQuaternion
		| FlagInvalidScale
		| FlagInvalidFov
		| FlagInvalidAspect
		| FlagInvalidProjection
	)) == 0;
	result.degraded = (flags & (
		FlagInvalidQuaternion
		| FlagInvalidScale
		| FlagScaleClamped
		| FlagInvalidFov
		| FlagFovClamped
		| FlagInvalidAspect
		| FlagAspectClamped
		| FlagInvalidProjection
	)) != 0;

	diagnostics.lastFlags = flags;
	impl.lastOutput = result;
	return true;
}

void BackgroundTransformComponent::read(Output& output) const
{
	std::lock_guard<std::mutex> lock(m_impl->mutex);
	output = m_impl->lastOutput;
}

void BackgroundTransformComponent::getDiagnostics(Diagnostics& diagnostics) const
{
	std::lock_guard<std::mutex> lock(m_impl->mutex);
	diagnostics = m_impl->diagnostics;

	uint32_t cacheSize = 0;
	for (const CacheSlot& slot : m_impl->cache)
	{
		if (slot.occupied)
		{
			++cacheSize;
		}
	}
	diagnostics.cacheSize = cacheSize;
}

void BackgroundTransformComponent::reset(uint32_t cameraId)
{
	std::lock_guard<std::mutex> lock(m_impl->mutex);
	for (CacheSlot& slot : m_impl->cache)
	{
		slot = CacheSlot{};
	}

	m_impl->cacheClock = 0;
	m_impl->activeCameraId = cameraId;
	m_impl->projectionCacheValid = false;
	m_impl->lastValidQuaternion[0] = 0.0f;
	m_impl->lastValidQuaternion[1] = 0.0f;
	m_impl->lastValidQuaternion[2] = 0.0f;
	m_impl->lastValidQuaternion[3] = 1.0f;
	m_impl->diagnostics = Diagnostics{};
	m_impl->diagnostics.cacheCapacity = static_cast<uint32_t>(m_impl->cache.size());
	m_impl->lastOutput = Output{};
	setIdentity(m_impl->lastOutput.matrix);
	setIdentity(m_impl->lastOutput.projection);
}

uint32_t BackgroundTransformComponent::cacheCapacity() const
{
	std::lock_guard<std::mutex> lock(m_impl->mutex);
	return static_cast<uint32_t>(m_impl->cache.size());
}

uint32_t BackgroundTransformComponent::cacheSize() const
{
	std::lock_guard<std::mutex> lock(m_impl->mutex);
	uint32_t size = 0;
	for (const CacheSlot& slot : m_impl->cache)
	{
		if (slot.occupied)
		{
			++size;
		}
	}
	return size;
}

} // namespace background_transform
