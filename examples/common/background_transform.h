#ifndef BACKGROUND_TRANSFORM_H_HEADER_GUARD
#define BACKGROUND_TRANSFORM_H_HEADER_GUARD

#include <cstdint>

namespace background_transform
{

/// Render-pipeline component that converts a camera orientation into a stable
/// background view transform.
///
/// The primary matrix uses the same 16-float layout and quaternion formula as
/// bx::mtxFromQuaternion()/bx::mtxLookAt(), so it can be passed directly to
/// bgfx::setViewTransform() or uploaded as a mat4 uniform. The component never
/// integrates orientation frame-to-frame: every result is derived from the
/// current input. Invalid input is sanitized and the last valid orientation is
/// retained. All mutable state is guarded by an internal mutex.
class BackgroundTransformComponent
{
public:
	static constexpr uint32_t kDefaultCacheCapacity = 32;
	static constexpr uint32_t kMaxCacheCapacity = 256;

	static constexpr float kDefaultFovYDegrees = 60.0f;
	static constexpr float kDefaultAspect = 16.0f / 9.0f;
	static constexpr float kMinScaleMagnitude = 1.0e-6f;
	static constexpr float kMaxScaleMagnitude = 1.0e6f;

	enum Flag : uint32_t
	{
		FlagNone = 0,
		FlagInvalidQuaternion = UINT32_C(1) << 0,
		FlagInvalidScale = UINT32_C(1) << 1,
		FlagScaleClamped = UINT32_C(1) << 2,
		FlagInvalidFov = UINT32_C(1) << 3,
		FlagFovClamped = UINT32_C(1) << 4,
		FlagInvalidAspect = UINT32_C(1) << 5,
		FlagAspectClamped = UINT32_C(1) << 6,
		FlagInvalidProjection = UINT32_C(1) << 7,
		FlagCameraSwitched = UINT32_C(1) << 8,
		FlagFallbackLastValid = UINT32_C(1) << 9,
		FlagCacheHit = UINT32_C(1) << 10,
		FlagDegraded = UINT32_C(1) << 11,
	};

	struct Input
	{
		/// Stable application/camera identifier. Changing it is counted as a switch.
		uint32_t cameraId = 0;

		/// Camera view-rotation quaternion in bx convention:
		/// bx::mtxFromQuaternion(q) is the rotation part of the camera view matrix.
		float quaternion[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

		/// Optional background-local scale; the sanitized value is exposed in Output::scale.
		float scale[3] = { 1.0f, 1.0f, 1.0f };

		/// Vertical field of view in degrees, matching the existing 36-sky call.
		float fovYDegrees = kDefaultFovYDegrees;
		float aspect = kDefaultAspect;
		float nearPlane = 0.1f;
		float farPlane = 2000.0f;

		/// True for OpenGL [-1,1] depth; false for [0,1] depth APIs.
		uint8_t homogeneousDepth = 1;
	};

	struct Output
	{
		/// Pure rotation, zero translation, bx/bgfx matrix layout.
		float matrix[16];

		/// Finite safe perspective matrix built from the sanitized FOV/aspect.
		float projection[16];

		/// Sanitized scale that callers can compose with matrix via setScaleMatrix().
		float scale[3] = { 1.0f, 1.0f, 1.0f };

		float safeFovYDegrees = kDefaultFovYDegrees;
		float safeAspect = kDefaultAspect;
		float safeNearPlane = 0.1f;
		float safeFarPlane = 2000.0f;

		uint32_t cameraId = 0;
		uint32_t flags = FlagNone;
		bool valid = true;
		bool degraded = false;
	};

	struct Diagnostics
	{
		uint64_t frames = 0;
		uint64_t cacheHits = 0;
		uint64_t cacheMisses = 0;
		uint64_t cacheOverwrites = 0;
		uint64_t invalidQuaternions = 0;
		uint64_t invalidScales = 0;
		uint64_t clampedScales = 0;
		uint64_t invalidFovs = 0;
		uint64_t clampedFovs = 0;
		uint64_t invalidAspects = 0;
		uint64_t clampedAspects = 0;
		uint64_t invalidProjections = 0;
		uint64_t cameraSwitches = 0;
		uint64_t fallbackFrames = 0;
		uint32_t cacheCapacity = 0;
		uint32_t cacheSize = 0;
		uint32_t lastFlags = FlagNone;
		char lastWarning[96] = {};
	};

	explicit BackgroundTransformComponent(uint32_t cacheCapacity = kDefaultCacheCapacity);
	~BackgroundTransformComponent();

	BackgroundTransformComponent(const BackgroundTransformComponent&) = delete;
	BackgroundTransformComponent& operator=(const BackgroundTransformComponent&) = delete;

	/// Computes the current transform. Always fills @p output with finite data.
	/// Returns false only if @p output cannot be written by the caller contract.
	bool update(const Input& input, Output& output) noexcept;

	/// Thread-safe copy of the most recently published output.
	void read(Output& output) const;

	/// Thread-safe copy of counters and the latest degradation reason.
	void getDiagnostics(Diagnostics& diagnostics) const;

	/// Clears the bounded cache and retained fallback orientation.
	void reset(uint32_t cameraId = 0);

	uint32_t cacheCapacity() const;
	uint32_t cacheSize() const;

	static void setIdentity(float matrix[16]);

	/// Writes a diagonal scale matrix in bx/bgfx layout.
	static void setScaleMatrix(const float scale[3], float matrix[16]);

	/// Normalizes a quaternion in double precision and writes the bx-compatible
	/// rotation matrix. Malformed quaternions produce identity.
	static void quaternionToMatrix(const float quaternion[4], float matrix[16]);

	/// Builds a finite bx-compatible left-handed perspective matrix.
	static void perspectiveMatrix(
		float matrix[16]
		, float fovYDegrees
		, float aspect
		, float nearPlane
		, float farPlane
		, bool homogeneousDepth
	);

	/// Matrix multiplication with the same element order as bx::mtxMul.
	static void multiplyMatrix(const float a[16], const float b[16], float result[16]);

private:
	struct Impl;
	Impl* m_impl;
};

} // namespace background_transform

#endif // BACKGROUND_TRANSFORM_H_HEADER_GUARD
