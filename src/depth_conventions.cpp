/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#include <bgfx/depth_conventions.h>

#include <cmath>
#include <cstdio>
#include <cstring>

namespace bgfx
{
namespace depth_conventions
{

const ConventionTableEntry* findConventionEntry(RendererType::Enum _backend)
{
	const uint32_t index = static_cast<uint32_t>(_backend);
	if (index >= RendererType::Count)
	{
		return nullptr;
	}

	return &kBackendConventionTable[index];
}

const ConventionTableEntry& conventionEntry(RendererType::Enum _backend)
{
	const ConventionTableEntry* entry = findConventionEntry(_backend);
	return nullptr != entry ? *entry : kBackendConventionTable[RendererType::Noop];
}

bool tableIsConsistent()
{
	for (uint32_t ii = 0; ii < RendererType::Count; ++ii)
	{
		const ConventionTableEntry& entry = kBackendConventionTable[ii];
		if (entry.backend != static_cast<RendererType::Enum>(ii)
		||  nullptr == entry.backendName
		||  nullptr == entry.projectionConvention
		||  entry.zMin >= entry.zMax
		||  (entry.yAxisSign != 1.0f && entry.yAxisSign != -1.0f))
		{
			return false;
		}

		if (ZRange::ZeroToOne == entry.zRange
		&& (entry.zMin != 0.0f || entry.zMax != 1.0f))
		{
			return false;
		}

		if (ZRange::MinusOneToOne == entry.zRange
		&& (entry.zMin != -1.0f || entry.zMax != 1.0f))
		{
			return false;
		}

		if ((YDirection::BottomToTop == entry.yDirection && entry.yAxisSign != 1.0f)
		||  (YDirection::TopToBottom == entry.yDirection && entry.yAxisSign != -1.0f))
		{
			return false;
		}

		if (entry.expectedHomogeneousDepth != (ZRange::MinusOneToOne == entry.zRange)
		||  entry.expectedOriginBottomLeft != (YDirection::BottomToTop == entry.yDirection))
		{
			return false;
		}
	}

	return true;
}

const char* statusName(Status _status)
{
	switch (_status)
	{
	case Status::Ok:                         return "Ok";
	case Status::InvalidArgument:            return "InvalidArgument";
	case Status::UnknownBackend:             return "UnknownBackend";
	case Status::TableInvariant:            return "TableInvariant";
	case Status::ZRangeMismatch:             return "ZRangeMismatch";
	case Status::YDirectionMismatch:        return "YDirectionMismatch";
	case Status::NonFiniteMatrix:            return "NonFiniteMatrix";
	case Status::ProjectionShapeMismatch:    return "ProjectionShapeMismatch";
	case Status::ConventionMismatch:          return "ConventionMismatch";
	case Status::BackendChangedDuringCommit: return "BackendChangedDuringCommit";
	case Status::SubmissionNotActive:         return "SubmissionNotActive";
	default:                                 return "CompositeValidationFailure";
	}
}

ZRange zRangeFromHomogeneousDepth(bool _homogeneousDepth)
{
	return _homogeneousDepth ? ZRange::MinusOneToOne : ZRange::ZeroToOne;
}

YDirection yDirectionFromOriginBottomLeft(bool _originBottomLeft)
{
	return _originBottomLeft ? YDirection::BottomToTop : YDirection::TopToBottom;
}

RuntimeConvention fromCaps(const Caps& _caps)
{
	RuntimeConvention result;
	result.backend = _caps.rendererType;
	result.capsHomogeneousDepth = _caps.homogeneousDepth;
	result.capsOriginBottomLeft = _caps.originBottomLeft;
	result.zRange = zRangeFromHomogeneousDepth(_caps.homogeneousDepth);
	result.yDirection = yDirectionFromOriginBottomLeft(_caps.originBottomLeft);
	return result;
}

static void appendIssue(char* _message, size_t _capacity, const char* _text)
{
	const size_t current = std::strlen(_message);
	std::snprintf(_message + current, _capacity - current, "%s%s", 0 == current ? "" : "; ", _text);
}

ValidationReport validateRuntimeConvention(const RuntimeConvention& _observed)
{
	ValidationReport report;
	const ConventionTableEntry* expected = findConventionEntry(_observed.backend);
	report.expected = expected;

	if (nullptr == expected)
	{
		report.issueMask |= static_cast<uint32_t>(Status::UnknownBackend);
		appendIssue(report.message, sizeof(report.message), "unknown renderer backend");
	}

	if (!tableIsConsistent())
	{
		report.issueMask |= static_cast<uint32_t>(Status::TableInvariant);
		appendIssue(report.message, sizeof(report.message), "backend convention table is inconsistent");
	}

	if (zRangeFromHomogeneousDepth(_observed.capsHomogeneousDepth) != _observed.zRange
	||  yDirectionFromOriginBottomLeft(_observed.capsOriginBottomLeft) != _observed.yDirection)
	{
		report.issueMask |= static_cast<uint32_t>(Status::TableInvariant);
		appendIssue(report.message, sizeof(report.message), "runtime Z/Y enum does not match Caps booleans");
	}

	if (nullptr != expected)
	{
		if (_observed.capsHomogeneousDepth != expected->expectedHomogeneousDepth)
		{
			report.issueMask |= static_cast<uint32_t>(Status::ZRangeMismatch);
			appendIssue(report.message, sizeof(report.message), "Caps.homogeneousDepth does not match table Z range");
		}

		if (_observed.capsOriginBottomLeft != expected->expectedOriginBottomLeft)
		{
			report.issueMask |= static_cast<uint32_t>(Status::YDirectionMismatch);
			appendIssue(report.message, sizeof(report.message), "Caps.originBottomLeft does not match table Y direction");
		}

		if (0 == report.message[0])
		{
			std::snprintf(report.message, sizeof(report.message), "%s: Z [%g,%g], Y %s, %s"
				, expected->backendName
				, double(expected->zMin)
				, double(expected->zMax)
				, YDirection::BottomToTop == expected->yDirection ? "bottom-to-top" : "top-to-bottom"
				, expected->projectionConvention
				);
		}
	}

	report.status = static_cast<Status>(report.issueMask);
	report.ok = 0 == report.issueMask;
	return report;
}

ValidationReport validateCapsConvention(const Caps& _caps)
{
	return validateRuntimeConvention(fromCaps(_caps));
}

MatrixRemap remapBetween(const ConventionTableEntry& _source, const ConventionTableEntry& _target)
{
	MatrixRemap remap;
	const float sourceRange = _source.zMax - _source.zMin;
	const float targetRange = _target.zMax - _target.zMin;
	remap.zScale = targetRange / sourceRange;
	remap.zOffset = _target.zMin - remap.zScale * _source.zMin;
	remap.yScale = _target.yAxisSign / _source.yAxisSign;
	return remap;
}

MatrixRemap remapBetween(RendererType::Enum _source, RendererType::Enum _target)
{
	return remapBetween(conventionEntry(_source), conventionEntry(_target));
}

void convertProjectionMatrix(
	  const float _source[16]
	, float _destination[16]
	, const MatrixRemap& _remap
	)
{
	const float* source = _source;
	float* destination = _destination;

	destination[ 0] = source[ 0];
	destination[ 4] = source[ 4];
	destination[ 8] = source[ 8];
	destination[12] = source[12];

	destination[ 1] = _remap.yScale * source[ 1];
	destination[ 5] = _remap.yScale * source[ 5];
	destination[ 9] = _remap.yScale * source[ 9];
	destination[13] = _remap.yScale * source[13];

	destination[ 2] = _remap.zScale * source[ 2] + _remap.zOffset * source[ 3];
	destination[ 6] = _remap.zScale * source[ 6] + _remap.zOffset * source[ 7];
	destination[10] = _remap.zScale * source[10] + _remap.zOffset * source[11];
	destination[14] = _remap.zScale * source[14] + _remap.zOffset * source[15];

	destination[ 3] = source[ 3];
	destination[ 7] = source[ 7];
	destination[11] = source[11];
	destination[15] = source[15];
}

void convertProjectionMatrix(
	  const float _source[16]
	, float _destination[16]
	, const ConventionTableEntry& _sourceConvention
	, const ConventionTableEntry& _targetConvention
	)
{
	convertProjectionMatrix(_source, _destination, remapBetween(_sourceConvention, _targetConvention));
}

bool matrixIsFinite(const float _matrix[16])
{
	for (uint32_t ii = 0; ii < 16; ++ii)
	{
		if (!std::isfinite(_matrix[ii]))
		{
			return false;
		}
	}
	return true;
}

ProjectionKind inspectProjection(const float _matrix[16])
{
	if (std::abs(_matrix[11]) <= 1.0e-5f
	&&  std::abs(_matrix[15] - 1.0f) <= 1.0e-5f)
	{
		return ProjectionKind::Orthographic;
	}

	if (std::abs(_matrix[15]) <= 1.0e-5f
	&&  std::abs(_matrix[11]) > 1.0e-5f)
	{
		return ProjectionKind::Perspective;
	}

	return ProjectionKind::Unknown;
}

ValidationReport validateProjectionMatrix(
	  const float _matrix[16]
	, const ConventionTableEntry& _expected
	, ProjectionKind _kind
	)
{
	ValidationReport report;
	report.expected = &_expected;

	if (nullptr == _matrix)
	{
		report.issueMask |= static_cast<uint32_t>(Status::InvalidArgument);
		std::snprintf(report.message, sizeof(report.message), "projection matrix is null");
		report.status = Status::InvalidArgument;
		report.ok = false;
		return report;
	}

	if (!matrixIsFinite(_matrix))
	{
		report.issueMask |= static_cast<uint32_t>(Status::NonFiniteMatrix);
		appendIssue(report.message, sizeof(report.message), "projection matrix contains NaN or infinity");
	}

	const ProjectionKind inferred = inspectProjection(_matrix);
	const ProjectionKind kind = ProjectionKind::Unknown == _kind ? inferred : _kind;

	if (ProjectionKind::Orthographic == kind
	&& (std::abs(_matrix[11]) > 1.0e-4f || std::abs(_matrix[15] - 1.0f) > 1.0e-4f))
	{
		report.issueMask |= static_cast<uint32_t>(Status::ProjectionShapeMismatch);
		appendIssue(report.message, sizeof(report.message), "orthographic matrix has perspective clip row");
	}

	if (ProjectionKind::Perspective == kind
	&& (std::abs(_matrix[15]) > 1.0e-4f || std::abs(_matrix[11]) <= 1.0e-4f))
	{
		report.issueMask |= static_cast<uint32_t>(Status::ProjectionShapeMismatch);
		appendIssue(report.message, sizeof(report.message), "perspective matrix has orthographic clip row");
	}

	if (ProjectionKind::Unknown == kind)
	{
		report.issueMask |= static_cast<uint32_t>(Status::ProjectionShapeMismatch);
		appendIssue(report.message, sizeof(report.message), "projection shape cannot be identified");
	}

	if (0 == report.message[0])
	{
		std::snprintf(report.message, sizeof(report.message), "%s projection matrix is structurally valid", _expected.backendName);
	}

	report.status = static_cast<Status>(report.issueMask);
	report.ok = 0 == report.issueMask;
	return report;
}

void makeTestPerspective(
	  float _matrix[16]
	, float _fovyRadians
	, float _aspect
	, float _near
	, float _far
	, ZRange _zRange
	, YDirection _yDirection
	)
{
	const bool homogeneousDepth = ZRange::MinusOneToOne == _zRange;
	const float tangentHalfFovy = std::tan(_fovyRadians * 0.5f);
	const float verticalScale = 1.0f / tangentHalfFovy;
	const float horizontalScale = verticalScale / _aspect;
	const float depthDiff = _far - _near;
	const float depthScale = homogeneousDepth
		? (_far + _near) / depthDiff
		: _far / depthDiff
		;
	const float depthOffset = homogeneousDepth
		? (2.0f * _far * _near) / depthDiff
		: _near * depthScale
		;
	const float ySign = YDirection::TopToBottom == _yDirection ? -1.0f : 1.0f;

	std::memset(_matrix, 0, sizeof(float) * 16);
	_matrix[0] = horizontalScale;
	_matrix[5] = ySign * verticalScale;
	_matrix[10] = depthScale;
	_matrix[11] = 1.0f;
	_matrix[14] = -depthOffset;
}

void makeTestOrthographic(
	  float _matrix[16]
	, float _left
	, float _right
	, float _bottom
	, float _top
	, float _near
	, float _far
	, ZRange _zRange
	, YDirection _yDirection
	)
{
	const bool homogeneousDepth = ZRange::MinusOneToOne == _zRange;
	const float xScale = 2.0f / (_right - _left);
	const float yScale = 2.0f / (_top - _bottom);
	const float zScale = (homogeneousDepth ? 2.0f : 1.0f) / (_far - _near);
	const float xOffset = (_left + _right) / (_left - _right);
	const float yOffset = (_top + _bottom) / (_bottom - _top);
	const float zOffset = homogeneousDepth
		? (_near + _far) / (_near - _far)
		: _near / (_near - _far)
		;
	const float ySign = YDirection::TopToBottom == _yDirection ? -1.0f : 1.0f;

	std::memset(_matrix, 0, sizeof(float) * 16);
	_matrix[0] = xScale;
	_matrix[5] = ySign * yScale;
	_matrix[10] = zScale;
	_matrix[12] = xOffset;
	_matrix[13] = yOffset;
	_matrix[14] = zOffset;
	_matrix[15] = 1.0f;
}

ConventionSubmissionGuard::ConventionSubmissionGuard() = default;

ValidationReport ConventionSubmissionGuard::applyBackend(
	  RendererType::Enum _backend
	, bool _capsHomogeneousDepth
	, bool _capsOriginBottomLeft
	, bool _isSwitch
	)
{
	RuntimeConvention observed;
	observed.backend = _backend;
	observed.capsHomogeneousDepth = _capsHomogeneousDepth;
	observed.capsOriginBottomLeft = _capsOriginBottomLeft;
	observed.zRange = zRangeFromHomogeneousDepth(_capsHomogeneousDepth);
	observed.yDirection = yDirectionFromOriginBottomLeft(_capsOriginBottomLeft);

	const ValidationReport report = validateRuntimeConvention(observed);
	m_backend = _backend;
	++m_generation;
	if (_isSwitch)
	{
		++m_switchCount;
	}

	if (!m_submissionOpen)
	{
		m_submissionStatus = report.ok ? Status::Ok : report.status;
	}

	return report;
}

ValidationReport ConventionSubmissionGuard::initialize(
	  RendererType::Enum _backend
	, bool _capsHomogeneousDepth
	, bool _capsOriginBottomLeft
	)
{
	m_generation = 0;
	m_switchCount = 0;
	m_submissionOpen = false;
	m_submissionGeneration = 0;
	m_checked = 0;
	m_rejected = 0;
	m_submissionStatus = Status::Ok;
	return applyBackend(_backend, _capsHomogeneousDepth, _capsOriginBottomLeft, false);
}

ValidationReport ConventionSubmissionGuard::switchBackend(
	  RendererType::Enum _backend
	, bool _capsHomogeneousDepth
	, bool _capsOriginBottomLeft
	)
{
	return applyBackend(_backend, _capsHomogeneousDepth, _capsOriginBottomLeft, true);
}

bool ConventionSubmissionGuard::beginSubmission()
{
	if (m_submissionOpen)
	{
		return false;
	}

	m_submissionOpen = true;
	m_submissionGeneration = m_generation;
	m_submissionStatus = Status::Ok;
	return true;
}

Status ConventionSubmissionGuard::checkProjection(const float _matrix[16], ProjectionKind _kind)
{
	++m_checked;

	if (!m_submissionOpen)
	{
		++m_rejected;
		m_submissionStatus |= Status::SubmissionNotActive;
		return Status::SubmissionNotActive;
	}

	if (m_generation != m_submissionGeneration)
	{
		++m_rejected;
		m_submissionStatus |= Status::BackendChangedDuringCommit;
		return Status::BackendChangedDuringCommit;
	}

	const ValidationReport report = validateProjectionMatrix(_matrix, conventionEntry(m_backend), _kind);
	if (!report.ok)
	{
		++m_rejected;
		m_submissionStatus |= report.status;
		return report.status;
	}

	return Status::Ok;
}

Status ConventionSubmissionGuard::commitSubmission()
{
	if (!m_submissionOpen)
	{
		return Status::SubmissionNotActive;
	}

	if (m_generation != m_submissionGeneration)
	{
		m_submissionStatus |= Status::BackendChangedDuringCommit;
	}

	const Status result = m_submissionStatus;
	m_submissionOpen = false;
	return result;
}

void ConventionSubmissionGuard::cancelSubmission()
{
	m_submissionOpen = false;
	m_submissionStatus = Status::Ok;
}

RendererType::Enum ConventionSubmissionGuard::activeBackend() const
{
	return m_backend;
}

uint64_t ConventionSubmissionGuard::generation() const
{
	return m_generation;
}

bool ConventionSubmissionGuard::submissionOpen() const
{
	return m_submissionOpen;
}

uint32_t ConventionSubmissionGuard::checkedProjectionCount() const
{
	return m_checked;
}

uint32_t ConventionSubmissionGuard::rejectedProjectionCount() const
{
	return m_rejected;
}

uint64_t ConventionSubmissionGuard::switchCount() const
{
	return m_switchCount;
}

ConventionSubmissionGuard& globalConventionGuard()
{
	static ConventionSubmissionGuard guard;
	return guard;
}

} // namespace depth_conventions
} // namespace bgfx
