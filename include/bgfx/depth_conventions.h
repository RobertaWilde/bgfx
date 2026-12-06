/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#ifndef BGFX_DEPTH_CONVENTIONS_H_HEADER_GUARD
#define BGFX_DEPTH_CONVENTIONS_H_HEADER_GUARD

#include <bgfx/bgfx.h>

#include <cstddef>
#include <cstdint>

namespace bgfx
{
namespace depth_conventions
{

enum class ZRange : uint8_t
{
	Unknown = 0,
	ZeroToOne = 1,
	MinusOneToOne = 2,
};

enum class YDirection : int8_t
{
	Unknown = 0,
	BottomToTop = 1,
	TopToBottom = -1,
};

enum class ProjectionModel : uint8_t
{
	Unknown = 0,
	NoopIdentity = 1,
	NativeConsole = 2,
	BxColumnMajor = 3,
	Direct3D = 4,
	Vulkan = 5,
	Metal = 6,
	WebGPU = 7,
	OpenGlClipControl = 8,
};

enum class Status : uint32_t
{
	Ok = 0,
	InvalidArgument = 1u << 0,
	UnknownBackend = 1u << 1,
	TableInvariant = 1u << 2,
	ZRangeMismatch = 1u << 3,
	YDirectionMismatch = 1u << 4,
	NonFiniteMatrix = 1u << 5,
	ProjectionShapeMismatch = 1u << 6,
	ConventionMismatch = 1u << 7,
	BackendChangedDuringCommit = 1u << 8,
	SubmissionNotActive = 1u << 9,
};

inline Status operator|(Status _lhs, Status _rhs)
{
	return static_cast<Status>(static_cast<uint32_t>(_lhs) | static_cast<uint32_t>(_rhs) );
}

inline Status& operator|=(Status& _lhs, Status _rhs)
{
	_lhs = _lhs | _rhs;
	return _lhs;
}

inline bool hasStatus(Status _value, Status _flag)
{
	return 0 != (static_cast<uint32_t>(_value) & static_cast<uint32_t>(_flag) );
}

/// One row of the mandatory backend convention table.
///
/// `yAxisSign` is the sign of increasing NDC Y relative to the top of the
/// rendered surface: +1 means +Y points from bottom to top (OpenGL), -1 means
/// +Y points from top to bottom (the bgfx Caps::originBottomLeft == false
/// contract used by D3D/Vulkan/Metal/WebGPU paths).
struct ConventionTableEntry
{
	RendererType::Enum backend;
	const char* backendName;
	ZRange zRange;
	float zMin;
	float zMax;
	YDirection yDirection;
	float yAxisSign;
	ProjectionModel projectionModel;
	bool expectedHomogeneousDepth;
	bool expectedOriginBottomLeft;
	const char* projectionConvention;
};

/// Backend -> NDC Z range -> NDC Y direction -> projection convention.
/// The enum order matches `bgfx::RendererType::Enum`.
constexpr ConventionTableEntry kBackendConventionTable[RendererType::Count] =
{
	{ RendererType::Noop,      "Noop",      ZRange::ZeroToOne,        0.0f, 1.0f, YDirection::TopToBottom, -1.0f, ProjectionModel::NoopIdentity,      false, false, "identity/no-render contract" },
	{ RendererType::Agc,       "AGC",       ZRange::ZeroToOne,        0.0f, 1.0f, YDirection::TopToBottom, -1.0f, ProjectionModel::NativeConsole,     false, false, "console depth [0,1], top-left surface Y" },
	{ RendererType::Direct3D11, "Direct3D11", ZRange::ZeroToOne,      0.0f, 1.0f, YDirection::TopToBottom, -1.0f, ProjectionModel::Direct3D,          false, false, "D3D column-major projection, Z [0,1]" },
	{ RendererType::Direct3D12, "Direct3D12", ZRange::ZeroToOne,      0.0f, 1.0f, YDirection::TopToBottom, -1.0f, ProjectionModel::Direct3D,          false, false, "D3D column-major projection, Z [0,1]" },
	{ RendererType::Gnm,        "GNM",       ZRange::ZeroToOne,        0.0f, 1.0f, YDirection::TopToBottom, -1.0f, ProjectionModel::NativeConsole,     false, false, "GNM depth [0,1], top-left surface Y" },
	{ RendererType::Metal,      "Metal",     ZRange::ZeroToOne,        0.0f, 1.0f, YDirection::TopToBottom, -1.0f, ProjectionModel::Metal,             false, false, "Metal column-major projection, Z [0,1]" },
	{ RendererType::Nvn,        "NVN",       ZRange::ZeroToOne,        0.0f, 1.0f, YDirection::TopToBottom, -1.0f, ProjectionModel::NativeConsole,     false, false, "NVN depth [0,1], top-left surface Y" },
	{ RendererType::OpenGLES,   "OpenGLES",  ZRange::MinusOneToOne,   -1.0f, 1.0f, YDirection::BottomToTop,  1.0f, ProjectionModel::BxColumnMajor,      true,  true,  "OpenGL-style column-major projection, Z [-1,1]" },
	{ RendererType::OpenGL,     "OpenGL",    ZRange::MinusOneToOne,   -1.0f, 1.0f, YDirection::BottomToTop,  1.0f, ProjectionModel::BxColumnMajor,      true,  true,  "OpenGL-style column-major projection, Z [-1,1]" },
	{ RendererType::Vulkan,     "Vulkan",    ZRange::ZeroToOne,        0.0f, 1.0f, YDirection::TopToBottom, -1.0f, ProjectionModel::Vulkan,             false, false, "Vulkan projection with flipped viewport Y, Z [0,1]" },
	{ RendererType::WebGPU,    "WebGPU",    ZRange::ZeroToOne,        0.0f, 1.0f, YDirection::TopToBottom, -1.0f, ProjectionModel::WebGPU,             false, false, "WebGPU clip projection, Z [0,1]" },
};

const ConventionTableEntry* findConventionEntry(RendererType::Enum _backend);
const ConventionTableEntry& conventionEntry(RendererType::Enum _backend);
bool tableIsConsistent();
const char* statusName(Status _status);

struct RuntimeConvention
{
	RendererType::Enum backend = RendererType::Noop;
	ZRange zRange = ZRange::Unknown;
	YDirection yDirection = YDirection::Unknown;
	bool capsHomogeneousDepth = false;
	bool capsOriginBottomLeft = false;
};

RuntimeConvention fromCaps(const Caps& _caps);
ZRange zRangeFromHomogeneousDepth(bool _homogeneousDepth);
YDirection yDirectionFromOriginBottomLeft(bool _originBottomLeft);

struct ValidationReport
{
	bool ok = true;
	Status status = Status::Ok;
	uint32_t issueMask = 0;
	const ConventionTableEntry* expected = nullptr;
	char message[256] = {};
};

ValidationReport validateRuntimeConvention(const RuntimeConvention& _observed);
ValidationReport validateCapsConvention(const Caps& _caps);

struct MatrixRemap
{
	float zScale = 1.0f;
	float zOffset = 0.0f;
	float yScale = 1.0f;
};

MatrixRemap remapBetween(const ConventionTableEntry& _source, const ConventionTableEntry& _target);
MatrixRemap remapBetween(RendererType::Enum _source, RendererType::Enum _target);

/// Applies an NDC affine remap to a bgfx/bx column-major 4x4 projection.
/// The transform is implemented as `P_dst = C * P_src`, where C remaps the
/// clip Y row and maps `z_ndc_dst = zScale * z_ndc_src + zOffset`.
void convertProjectionMatrix(
	  const float _source[16]
	, float _destination[16]
	, const MatrixRemap& _remap
	);

void convertProjectionMatrix(
	  const float _source[16]
	, float _destination[16]
	, const ConventionTableEntry& _sourceConvention
	, const ConventionTableEntry& _targetConvention
	);

enum class ProjectionKind : uint8_t
{
	Unknown = 0,
	Perspective = 1,
	Orthographic = 2,
};

ProjectionKind inspectProjection(const float _matrix[16]);
bool matrixIsFinite(const float _matrix[16]);

/// Checks a submitted projection against the expected backend row.
/// `_declaredOrthographic` may be supplied when the caller knows the matrix
/// generator; otherwise the matrix shape is inferred.
ValidationReport validateProjectionMatrix(
	  const float _matrix[16]
	, const ConventionTableEntry& _expected
	, ProjectionKind _kind = ProjectionKind::Unknown
	);

/// Builds the same centered perspective matrix used by bx::mtxProj for tests
/// and benchmarks. Storage is bgfx/bx column-major.
void makeTestPerspective(
	  float _matrix[16]
	, float _fovyRadians
	, float _aspect
	, float _near
	, float _far
	, ZRange _zRange
	, YDirection _yDirection = YDirection::BottomToTop
	);

/// Builds the same orthographic matrix shape used by bx::mtxOrtho.
void makeTestOrthographic(
	  float _matrix[16]
	, float _left
	, float _right
	, float _bottom
	, float _top
	, float _near
	, float _far
	, ZRange _zRange
	, YDirection _yDirection = YDirection::BottomToTop
	);

/// Per-frame/API submission guard. Each transaction pins the backend table
/// generation visible when the projection batch starts. A backend switch
/// while a transaction is open marks the transaction stale; commit then fails
/// with `BackendChangedDuringCommit` instead of mixing two conventions.
class ConventionSubmissionGuard
{
public:
	ConventionSubmissionGuard();

	ValidationReport initialize(RendererType::Enum _backend, bool _capsHomogeneousDepth, bool _capsOriginBottomLeft);
	ValidationReport switchBackend(RendererType::Enum _backend, bool _capsHomogeneousDepth, bool _capsOriginBottomLeft);

	bool beginSubmission();
	Status checkProjection(const float _matrix[16], ProjectionKind _kind = ProjectionKind::Unknown);
	Status commitSubmission();
	void cancelSubmission();

	RendererType::Enum activeBackend() const;
	uint64_t generation() const;
	bool submissionOpen() const;
	uint32_t checkedProjectionCount() const;
	uint32_t rejectedProjectionCount() const;
	uint64_t switchCount() const;

private:
	ValidationReport applyBackend(RendererType::Enum _backend, bool _homogeneousDepth, bool _originBottomLeft, bool _isSwitch);

	RendererType::Enum m_backend = RendererType::Noop;
	uint64_t m_generation = 0;
	uint64_t m_switchCount = 0;
	bool m_submissionOpen = false;
	uint64_t m_submissionGeneration = 0;
	uint32_t m_checked = 0;
	uint32_t m_rejected = 0;
	Status m_submissionStatus = Status::Ok;
};

/// Process-wide guard used by bgfx initialization and `setViewTransform`.
ConventionSubmissionGuard& globalConventionGuard();

} // namespace depth_conventions
} // namespace bgfx

#endif // BGFX_DEPTH_CONVENTIONS_H_HEADER_GUARD
