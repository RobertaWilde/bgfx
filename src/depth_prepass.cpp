/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#include <bgfx/depth_prepass.h>

#include <cmath>
#include <cstdio>
#include <limits>

namespace bgfx
{
namespace depth_prepass
{

const char* modeName(Mode _mode)
{
	switch (_mode)
	{
	case Mode::Disabled: return "Disabled";
	case Mode::Enabled:  return "Enabled";
	case Mode::Auto:     return "Auto";
	}

	return "Unknown";
}

const char* depthFuncName(DepthFunc _func)
{
	switch (_func)
	{
	case DepthFunc::Less:         return "Less";
	case DepthFunc::LessEqual:    return "LessEqual";
	case DepthFunc::Equal:        return "Equal";
	case DepthFunc::GreaterEqual: return "GreaterEqual";
	case DepthFunc::Greater:      return "Greater";
	case DepthFunc::NotEqual:     return "NotEqual";
	case DepthFunc::Never:        return "Never";
	case DepthFunc::Always:       return "Always";
	}

	return "Unknown";
}

const char* compatibilityName(Compatibility _compatibility)
{
	switch (_compatibility)
	{
	case Compatibility::Compatible:                    return "Compatible";
	case Compatibility::PrepassDisabled:                return "PrepassDisabled";
	case Compatibility::PrepassDepthTestDisabled:       return "PrepassDepthTestDisabled";
	case Compatibility::PrepassDepthWriteDisabled:      return "PrepassDepthWriteDisabled";
	case Compatibility::PrepassColorWriteEnabled:       return "PrepassColorWriteEnabled";
	case Compatibility::PrepassDepthFuncCannotEstablishDepth: return "PrepassDepthFuncCannotEstablishDepth";
	case Compatibility::MainDepthTestDisabled:          return "MainDepthTestDisabled";
	case Compatibility::MainDepthFuncMismatch:          return "MainDepthFuncMismatch";
	case Compatibility::DepthFormatMismatch:            return "DepthFormatMismatch";
	case Compatibility::SampleCountMismatch:            return "SampleCountMismatch";
	case Compatibility::DepthRangeMismatch:             return "DepthRangeMismatch";
	case Compatibility::DepthTargetMismatch:            return "DepthTargetMismatch";
	}

	return "Unknown";
}

const char* reasonName(Reason _reason)
{
	switch (_reason)
	{
	case Reason::InvalidInput:     return "InvalidInput";
	case Reason::ModeDisabled:     return "ModeDisabled";
	case Reason::ForcedEnabled:    return "ForcedEnabled";
	case Reason::AutoEnabled:      return "AutoEnabled";
	case Reason::AutoDisabled:     return "AutoDisabled";
	case Reason::HoldDeadband:     return "HoldDeadband";
	case Reason::HoldPendingEnable:  return "HoldPendingEnable";
	case Reason::HoldPendingDisable: return "HoldPendingDisable";
	case Reason::NoOverdraw:       return "NoOverdraw";
	case Reason::NoOpaqueSurface:  return "NoOpaqueSurface";
	case Reason::AllTransparent:   return "AllTransparent";
	case Reason::PassMismatch:     return "PassMismatch";
	case Reason::ZeroViewport:     return "ZeroViewport";
	}

	return "Unknown";
}

PassState passStateFromBgfxState(uint64_t _state, bool _prepass)
{
	PassState state;
	state.enabled    = true;
	state.colorWrite = 0 != (_state & (BGFX_STATE_WRITE_RGB|BGFX_STATE_WRITE_A) );
	state.depthWrite = 0 != (_state & BGFX_STATE_WRITE_Z);
	state.depthTest  = 0 != (_state & BGFX_STATE_DEPTH_TEST_MASK);

	switch (_state & BGFX_STATE_DEPTH_TEST_MASK)
	{
	case BGFX_STATE_DEPTH_TEST_LESS:     state.depthFunc = DepthFunc::Less;         break;
	case BGFX_STATE_DEPTH_TEST_LEQUAL:   state.depthFunc = DepthFunc::LessEqual;    break;
	case BGFX_STATE_DEPTH_TEST_EQUAL:    state.depthFunc = DepthFunc::Equal;        break;
	case BGFX_STATE_DEPTH_TEST_GEQUAL:   state.depthFunc = DepthFunc::GreaterEqual; break;
	case BGFX_STATE_DEPTH_TEST_GREATER:  state.depthFunc = DepthFunc::Greater;      break;
	case BGFX_STATE_DEPTH_TEST_NOTEQUAL: state.depthFunc = DepthFunc::NotEqual;     break;
	case BGFX_STATE_DEPTH_TEST_NEVER:    state.depthFunc = DepthFunc::Never;        break;
	case BGFX_STATE_DEPTH_TEST_ALWAYS:   state.depthFunc = DepthFunc::Always;       break;
	default:                             state.depthFunc = DepthFunc::Always;       break;
	}

	if (_prepass)
	{
		state.colorWrite = false;
		state.depthWrite = true;
		state.depthTest  = true;
	}

	return state;
}

static bool equalFloat(float _lhs, float _rhs)
{
	const float lhsAbs = std::fabs(_lhs);
	const float rhsAbs = std::fabs(_rhs);
	const float scale = 1.0f + (lhsAbs > rhsAbs ? lhsAbs : rhsAbs);
	return std::fabs(_lhs - _rhs) <= 0.00001f * scale;
}

static bool isFiniteNonNegative(float _value)
{
	return std::isfinite(_value) && _value >= 0.0f;
}

static bool depthFuncCanEstablishDepth(DepthFunc _func)
{
	return DepthFunc::Less         == _func
		|| DepthFunc::LessEqual    == _func
		|| DepthFunc::Greater      == _func
		|| DepthFunc::GreaterEqual == _func
		;
}

static bool mainFuncAcceptsPrepassDepth(DepthFunc _prepass, DepthFunc _main)
{
	switch (_prepass)
	{
	case DepthFunc::Less:
	case DepthFunc::LessEqual:
		return DepthFunc::LessEqual == _main || DepthFunc::Equal == _main;
	case DepthFunc::Greater:
	case DepthFunc::GreaterEqual:
		return DepthFunc::GreaterEqual == _main || DepthFunc::Equal == _main;
	default:
		break;
	}

	return false;
}

static uint64_t satMul(uint64_t _a, uint64_t _b, bool* _overflow)
{
	if (0 == _a || 0 == _b)
	{
		if (NULL != _overflow)
		{
			*_overflow = false;
		}
		return 0;
	}

	if (UINT64_MAX / _a < _b)
	{
		if (NULL != _overflow)
		{
			*_overflow = true;
		}
		return UINT64_MAX;
	}

	if (NULL != _overflow)
	{
		*_overflow = false;
	}
	return _a * _b;
}

static uint64_t satAdd(uint64_t _a, uint64_t _b, bool* _overflow)
{
	if (UINT64_MAX - _a < _b)
	{
		if (NULL != _overflow)
		{
			*_overflow = true;
		}
		return UINT64_MAX;
	}

	if (NULL != _overflow && !*_overflow)
	{
		*_overflow = false;
	}
	return _a + _b;
}

static int64_t satSubToI64(uint64_t _benefit, uint64_t _cost)
{
	if (_benefit >= _cost)
	{
		const uint64_t value = _benefit - _cost;
		return value > uint64_t(INT64_MAX) ? INT64_MAX : int64_t(value);
	}

	const uint64_t value = _cost - _benefit;
	return value > uint64_t(INT64_MAX) ? INT64_MIN : -int64_t(value);
}

static bool meetsMinimumNet(uint64_t _benefit, uint64_t _cost, uint64_t _minimum)
{
	return _benefit >= _cost
		&& _benefit - _cost >= _minimum
		;
}

static uint64_t floatCostToU64(double _cost)
{
	if (!(_cost >= 0.0) )
	{
		return 0;
	}

	if (_cost >= double(UINT64_MAX) )
	{
		return UINT64_MAX;
	}

	return uint64_t(_cost);
}

Compatibility Controller::checkCompatibility(const PassState& _prepass, const PassState& _main) const
{
	if (!_prepass.enabled)
	{
		return Compatibility::PrepassDisabled;
	}

	if (!_prepass.depthTest)
	{
		return Compatibility::PrepassDepthTestDisabled;
	}

	if (!_prepass.depthWrite)
	{
		return Compatibility::PrepassDepthWriteDisabled;
	}

	if (_prepass.colorWrite)
	{
		return Compatibility::PrepassColorWriteEnabled;
	}

	if (!depthFuncCanEstablishDepth(_prepass.depthFunc) )
	{
		return Compatibility::PrepassDepthFuncCannotEstablishDepth;
	}

	if (!_main.enabled || !_main.depthTest)
	{
		return Compatibility::MainDepthTestDisabled;
	}

	if (_prepass.depthFormat != _main.depthFormat)
	{
		return Compatibility::DepthFormatMismatch;
	}

	if (_prepass.sampleCount != _main.sampleCount)
	{
		return Compatibility::SampleCountMismatch;
	}

	if (_prepass.depthTarget != _main.depthTarget)
	{
		return Compatibility::DepthTargetMismatch;
	}

	if (!equalFloat(_prepass.depthRangeMin, _main.depthRangeMin)
	||  !equalFloat(_prepass.depthRangeMax, _main.depthRangeMax) )
	{
		return Compatibility::DepthRangeMismatch;
	}

	if (!mainFuncAcceptsPrepassDepth(_prepass.depthFunc, _main.depthFunc) )
	{
		return Compatibility::MainDepthFuncMismatch;
	}

	return Compatibility::Compatible;
}

Controller::Controller(const Config& _config)
	: m_historyHead(0)
	, m_historyCount(0)
	, m_prepassEnabled(false)
	, m_pendingFrames(0)
	, m_pendingEnable(false)
{
	setConfig(_config);
}

void Controller::reset()
{
	m_historyHead  = 0;
	m_historyCount = 0;
	m_prepassEnabled = false;
	m_pendingFrames  = 0;
	m_pendingEnable  = false;
}

void Controller::setConfig(const Config& _config)
{
	Config config = _config;

	if (uint32_t(config.mode) >= uint32_t(Mode::Auto)+1)
	{
		config.mode = Mode::Auto;
	}

	if (!std::isfinite(config.enableRatio))  config.enableRatio = 1.0f;
	if (!std::isfinite(config.disableRatio)) config.disableRatio = 0.0f;

	config.enableRatio  = config.enableRatio  > 0.0f ? config.enableRatio  : 0.0f;
	config.disableRatio = config.disableRatio > 0.0f ? config.disableRatio : 0.0f;

	if (config.disableRatio > config.enableRatio)
	{
		const float tmp = config.disableRatio;
		config.disableRatio = config.enableRatio;
		config.enableRatio  = tmp;
	}

	config.switchFrames = config.switchFrames < 1u   ? 1u   : config.switchFrames;
	config.switchFrames = config.switchFrames > 255u ? 255u : config.switchFrames;

	m_config = config;
	m_pendingFrames = 0;
	m_pendingEnable = false;
}

const Config& Controller::getConfig() const
{
	return m_config;
}

void Controller::setMode(Mode _mode)
{
	m_config.mode = _mode;
	m_pendingFrames = 0;
	m_pendingEnable = false;
}

Mode Controller::getMode() const
{
	return m_config.mode;
}

Record Controller::makeRecord(const FrameInput& _input) const
{
	Record record;
	record.frameNum = _input.frameNum;
	record.compatibility = checkCompatibility(_input.prepass, _input.main);

	const bool finite =
		   isFiniteNonNegative(_input.bandwidthGBps)
		&& isFiniteNonNegative(_input.depthBytesPerPixel)
		&& isFiniteNonNegative(_input.mainPassBytesPerFragment)
		&& isFiniteNonNegative(_input.prepassFragmentCostNs)
		&& isFiniteNonNegative(_input.mainPassFragmentCostNs)
		&& isFiniteNonNegative(_input.prepassTriangleCostNs)
		&& isFiniteNonNegative(_input.prepassDrawCostNs)
		&& isFiniteNonNegative(_input.prepass.depthRangeMin)
		&& isFiniteNonNegative(_input.prepass.depthRangeMax)
		&& isFiniteNonNegative(_input.main.depthRangeMin)
		&& isFiniteNonNegative(_input.main.depthRangeMax)
		;

	if (!finite)
	{
		record.reason = Reason::InvalidInput;
		return record;
	}

	if (0 == _input.viewportPixels)
	{
		record.reason = Reason::ZeroViewport;
		return record;
	}

	record.reason = Reason::HoldDeadband;

	record.totalFragments       = _input.totalFragments;
	record.opaqueFragments      = _input.opaqueFragments;
	record.transparentFragments = _input.transparentFragments;

	if (0 == record.totalFragments)
	{
		record.totalFragments = UINT64_MAX - _input.opaqueFragments < _input.transparentFragments
			? UINT64_MAX
			: _input.opaqueFragments + _input.transparentFragments
			;
	}

	if (record.totalFragments < record.opaqueFragments)
	{
		record.totalFragments = record.opaqueFragments;
	}

	if (0 == record.transparentFragments
	&&  record.totalFragments > record.opaqueFragments)
	{
		record.transparentFragments = record.totalFragments - record.opaqueFragments;
	}

	if (record.transparentFragments > record.totalFragments)
	{
		record.transparentFragments = record.totalFragments;
	}

	uint64_t visiblePixels = _input.opaqueCoveredPixels;
	if (0 == visiblePixels)
	{
		visiblePixels = _input.viewportPixels < record.opaqueFragments
			? _input.viewportPixels
			: record.opaqueFragments
			;
	}
	visiblePixels = visiblePixels < _input.viewportPixels ? visiblePixels : _input.viewportPixels;
	visiblePixels = visiblePixels < record.opaqueFragments ? visiblePixels : record.opaqueFragments;

	record.visibleOpaquePixels = visiblePixels;
	record.hiddenOpaqueFragments = record.opaqueFragments - visiblePixels;
	record.overdrawRate       = float((double)record.totalFragments       / (double)_input.viewportPixels);
	record.opaqueOverdrawRate = float((double)record.opaqueFragments      / (double)_input.viewportPixels);
	record.hiddenOverdrawRate = float((double)record.hiddenOpaqueFragments / (double)_input.viewportPixels);

	const double bandwidth = 0.0f == _input.bandwidthGBps
		? 0.0
		: double(_input.bandwidthGBps)
		;

	const uint64_t clearBytes = _input.prepassWritesClear
		? _input.viewportPixels
		: 0
		;
	bool overflow = false;
	const uint64_t clearBandwidth = satMul(clearBytes, uint64_t(_input.depthBytesPerPixel), &overflow);
	bool overflowWrite = false;
	const uint64_t writeBandwidth = satMul(visiblePixels, uint64_t(_input.depthBytesPerPixel), &overflowWrite);
	record.prepassBandwidthBytes = satAdd(clearBandwidth, writeBandwidth, &overflow);
	if (overflow || overflowWrite)
	{
		record.prepassBandwidthBytes = UINT64_MAX;
	}

	bool overflowSaved = false;
	const uint64_t savedBandwidth = satMul(record.hiddenOpaqueFragments, uint64_t(_input.mainPassBytesPerFragment), &overflowSaved);
	record.mainPassSavedBytes = savedBandwidth;

	double cost = 0.0;
	cost += double(record.opaqueFragments) * double(_input.prepassFragmentCostNs);
	cost += double(_input.prepassTriangles) * double(_input.prepassTriangleCostNs);
	cost += double(_input.opaqueDraws) * double(_input.prepassDrawCostNs);
	if (bandwidth > 0.0)
	{
		cost += double(record.prepassBandwidthBytes) / bandwidth;
	}
	else if (0 != record.prepassBandwidthBytes)
	{
		cost = double(UINT64_MAX);
	}

	double benefit = double(record.hiddenOpaqueFragments) * double(_input.mainPassFragmentCostNs);
	if (bandwidth > 0.0)
	{
		benefit += double(record.mainPassSavedBytes) / bandwidth;
	}

	record.prepassCostNs = floatCostToU64(cost);
	record.benefitNs     = floatCostToU64(benefit);
	record.netBenefitNs  = satSubToI64(record.benefitNs, record.prepassCostNs);
	record.benefitCostRatio = 0 == record.prepassCostNs
		? (0 == record.benefitNs ? 0.0f : std::numeric_limits<float>::max() )
		: float(double(record.benefitNs) / double(record.prepassCostNs))
		;

	return record;
}

bool Controller::updateAutoState(const Record& _record)
{
	const bool candidate = _record.benefitCostRatio >= m_config.enableRatio
		&& meetsMinimumNet(_record.benefitNs, _record.prepassCostNs, m_config.minimumNetBenefitNs)
		;
	const bool disable = _record.benefitCostRatio <= m_config.disableRatio
		|| !meetsMinimumNet(_record.benefitNs, _record.prepassCostNs, m_config.minimumNetBenefitNs)
		;

	bool request = m_prepassEnabled;

	if (!m_prepassEnabled)
	{
		if (candidate)
		{
			request = true;
		}
	}
	else if (disable)
	{
		request = false;
	}

	if (request == m_prepassEnabled)
	{
		m_pendingFrames = 0;
		m_pendingEnable = false;
		return false;
	}

	if (request == m_pendingEnable)
	{
		m_pendingFrames = uint8_t(uint32_t(m_pendingFrames)+1 < 255u ? uint32_t(m_pendingFrames)+1 : 255u);
	}
	else
	{
		m_pendingEnable = request;
		m_pendingFrames = 1;
	}

	if (m_pendingFrames >= m_config.switchFrames)
	{
		m_prepassEnabled = request;
		m_pendingFrames  = 0;
		m_pendingEnable  = false;
		return true;
	}

	return false;
}

const Record& Controller::decide(const FrameInput& _input)
{
	Record record = makeRecord(_input);

	if (Reason::InvalidInput == record.reason
	||  Reason::ZeroViewport == record.reason)
	{
		m_prepassEnabled = false;
		m_pendingFrames  = 0;
		m_pendingEnable  = false;
		record.prepassEnabled = false;
	}
	else if (Compatibility::Compatible != record.compatibility)
	{
		record.reason = Reason::PassMismatch;
		m_prepassEnabled = false;
		m_pendingFrames  = 0;
		m_pendingEnable  = false;
		record.prepassEnabled = false;
	}
	else if (0 == record.totalFragments)
	{
		record.reason = Reason::NoOverdraw;
		m_prepassEnabled = false;
		m_pendingFrames  = 0;
		m_pendingEnable  = false;
		record.prepassEnabled = false;
	}
	else if (0 == record.opaqueFragments)
	{
		record.reason = 0 != record.transparentFragments
			? Reason::AllTransparent
			: Reason::NoOpaqueSurface
			;
		m_prepassEnabled = false;
		m_pendingFrames  = 0;
		m_pendingEnable  = false;
		record.prepassEnabled = false;
	}
	else if (0 == record.hiddenOpaqueFragments)
	{
		record.reason = Reason::NoOverdraw;
		m_prepassEnabled = false;
		m_pendingFrames  = 0;
		m_pendingEnable  = false;
		record.prepassEnabled = false;
	}
	else if (Mode::Disabled == m_config.mode)
	{
		record.reason = Reason::ModeDisabled;
		m_prepassEnabled = false;
		m_pendingFrames  = 0;
		m_pendingEnable  = false;
		record.prepassEnabled = false;
	}
	else if (Mode::Enabled == m_config.mode)
	{
		record.reason = Reason::ForcedEnabled;
		record.candidateEnabled = true;
		record.prepassEnabled = true;
		m_prepassEnabled = true;
		m_pendingFrames  = 0;
		m_pendingEnable  = false;
	}
	else
	{
		record.candidateEnabled = record.benefitCostRatio >= m_config.enableRatio
			&& meetsMinimumNet(record.benefitNs, record.prepassCostNs, m_config.minimumNetBenefitNs)
			;
		const bool disableCandidate = record.benefitCostRatio <= m_config.disableRatio
			|| !meetsMinimumNet(record.benefitNs, record.prepassCostNs, m_config.minimumNetBenefitNs)
			;

		const bool toggled = updateAutoState(record);
		record.prepassEnabled = m_prepassEnabled;
		record.pendingFrames  = m_pendingFrames;
		record.pendingEnable  = m_pendingEnable;
		record.togglePending  = 0 != m_pendingFrames;

		if (toggled)
		{
			record.reason = m_prepassEnabled
				? Reason::AutoEnabled
				: Reason::AutoDisabled
				;
		}
		else if (0 != m_pendingFrames)
		{
			record.reason = m_pendingEnable
				? Reason::HoldPendingEnable
				: Reason::HoldPendingDisable
				;
		}
		else if (m_prepassEnabled && record.candidateEnabled)
		{
			record.reason = Reason::AutoEnabled;
		}
		else if (!m_prepassEnabled && disableCandidate)
		{
			record.reason = Reason::AutoDisabled;
		}
		else
		{
			record.reason = Reason::HoldDeadband;
		}
	}

	Record& slot = m_history[m_historyHead];
	slot = record;
	m_historyHead = (m_historyHead + 1) % kHistoryCapacity;
	m_historyCount = m_historyCount + 1 < kHistoryCapacity
		? m_historyCount + 1
		: kHistoryCapacity
		;

	return slot;
}

const Record& Controller::lastRecord() const
{
	if (0 == m_historyCount)
	{
		static const Record s_empty;
		return s_empty;
	}

	const uint32_t index = (m_historyHead + kHistoryCapacity - 1) % kHistoryCapacity;
	return m_history[index];
}

uint32_t Controller::historyCount() const
{
	return m_historyCount;
}

uint32_t Controller::historyCapacity() const
{
	return kHistoryCapacity;
}

const Record& Controller::historyAt(uint32_t _index) const
{
	if (_index >= m_historyCount)
	{
		return lastRecord();
	}

	const uint32_t start = (m_historyHead + kHistoryCapacity - m_historyCount) % kHistoryCapacity;
	return m_history[(start + _index) % kHistoryCapacity];
}

const char* recordReason(const Record& _record)
{
	if (Reason::PassMismatch == _record.reason)
	{
		return compatibilityName(_record.compatibility);
	}

	return reasonName(_record.reason);
}

size_t formatRecord(const Record& _record, char* _out, size_t _capacity)
{
	if (NULL == _out || 0 == _capacity)
	{
		return 0;
	}

	const int len = std::snprintf(
		  _out
		, _capacity
		, "frame=%u overdraw=%.3f opaque=%.3f hidden=%.3f "
		  "bytes=%llu savedBytes=%llu prepassCost=%lluns benefit=%lluns net=%lldns ratio=%.3f "
		  "enabled=%d candidate=%d pending=%u compatibility=%s reason=%s"
		, unsigned(_record.frameNum)
		, double(_record.overdrawRate)
		, double(_record.opaqueOverdrawRate)
		, double(_record.hiddenOverdrawRate)
		, (unsigned long long)_record.prepassBandwidthBytes
		, (unsigned long long)_record.mainPassSavedBytes
		, (unsigned long long)_record.prepassCostNs
		, (unsigned long long)_record.benefitNs
		, (long long)_record.netBenefitNs
		, double(_record.benefitCostRatio)
		, int(_record.prepassEnabled)
		, int(_record.candidateEnabled)
		, unsigned(_record.pendingFrames)
		, compatibilityName(_record.compatibility)
		, recordReason(_record)
		);

	return len < 0
		? 0
		: (size_t(len) < _capacity ? size_t(len) : _capacity)
		;
}

} // namespace depth_prepass
} // namespace bgfx
