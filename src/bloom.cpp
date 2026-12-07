/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#include <bgfx/bloom.h>

#include <cmath>
#include <cstdio>
#include <limits>

namespace bgfx
{
namespace bloom
{
namespace
{

bool isFinite(float _value)
{
	return std::isfinite(_value);
}

bool isFinite(double _value)
{
	return std::isfinite(_value);
}

uint32_t downsampledSize(uint32_t _size, uint32_t _shift)
{
	if (0 == _size)
	{
		return 0;
	}

	const uint64_t divisor = UINT64_C(1) << _shift;
	const uint64_t size = uint64_t(_size) + divisor - 1;
	return uint32_t(size / divisor);
}

void setMessage(char _message[192], const char* _text)
{
	std::snprintf(_message, 192, "%s", _text);
}

} // namespace

const char* statusName(Status _status)
{
	switch (_status)
	{
	case Status::Ok:                 return "Ok";
	case Status::InvalidSize:        return "InvalidSize";
	case Status::InvalidLevelCount:  return "InvalidLevelCount";
	case Status::InvalidThreshold:   return "InvalidThreshold";
	case Status::InvalidSoftKnee:    return "InvalidSoftKnee";
	case Status::InvalidIntensity:   return "InvalidIntensity";
	case Status::InvalidWeight:      return "InvalidWeight";
	case Status::NonFiniteValue:     return "NonFiniteValue";
	case Status::WeightSumMismatch:  return "WeightSumMismatch";
	case Status::EnergyMismatch:     return "EnergyMismatch";
	default:                         return "MultipleErrors";
	}
}

PlanResult createPlan(
	  const Settings& _settings
	, uint32_t _sourceWidth
	, uint32_t _sourceHeight
	)
{
	PlanResult result;
	Plan& plan = result.plan;

	if (0 == _sourceWidth
	||  0 == _sourceHeight)
	{
		result.status |= Status::InvalidSize;
	}

	if (0 == _settings.levelCount
	||  kMaxLevels < _settings.levelCount)
	{
		result.status |= Status::InvalidLevelCount;
	}

	if (!isFinite(_settings.threshold)
	||  0.0f > _settings.threshold)
	{
		result.status |= Status::InvalidThreshold;
	}

	if (!isFinite(_settings.softKnee)
	||  0.0f > _settings.softKnee)
	{
		result.status |= Status::InvalidSoftKnee;
	}

	if (!isFinite(_settings.intensity)
	||  0.0f > _settings.intensity)
	{
		result.status |= Status::InvalidIntensity;
	}

	plan.sourceWidth  = _sourceWidth;
	plan.sourceHeight = _sourceHeight;
	plan.levelCount   = _settings.levelCount;
	plan.threshold    = _settings.threshold;
	plan.softKnee     = _settings.softKnee;
	plan.intensity    = _settings.intensity;

	double weightSum = 0.0;

	for (uint32_t ii = 0; ii < kMaxLevels; ++ii)
	{
		Level& level = plan.levels[ii];
		level.index = ii;
		level.weight = _settings.weights[ii];

		if (!isFinite(level.weight)
		||  0.0f > level.weight)
		{
			result.status |= Status::InvalidWeight;
			level.weight = 0.0f;
		}

		if (ii < plan.levelCount)
		{
			const uint32_t shift = ii + 1;
			level.downsampleFactor = 1u << shift;
			level.width  = downsampledSize(_sourceWidth,  shift);
			level.height = downsampledSize(_sourceHeight, shift);
			level.pixels = uint64_t(level.width) * uint64_t(level.height);
			weightSum += double(level.weight);
		}
		else
		{
			level.downsampleFactor = 0;
			level.width  = 0;
			level.height = 0;
			level.pixels = 0;
		}
	}

	if (Status::Ok != result.status)
	{
		return result;
	}

	plan.weightSum = weightSum;
	plan.hasWeights = 0.0 < weightSum;

	if (plan.hasWeights)
	{
		for (uint32_t ii = 0; ii < plan.levelCount; ++ii)
		{
			Level& level = plan.levels[ii];
			level.normalizedWeight = float(double(level.weight) / weightSum);
			level.energyContribution = double(level.normalizedWeight);
		}
	}
	else
	{
		for (uint32_t ii = 0; ii < plan.levelCount; ++ii)
		{
			plan.levels[ii].normalizedWeight = 0.0f;
			plan.levels[ii].energyContribution = 0.0;
		}
	}

	double normalizedWeightSum = 0.0;
	double energyContributionSum = 0.0;

	for (uint32_t ii = 0; ii < plan.levelCount; ++ii)
	{
		const Level& level = plan.levels[ii];
		normalizedWeightSum += double(level.normalizedWeight);
		energyContributionSum += level.energyContribution;
	}

	plan.normalizedWeightSum = normalizedWeightSum;
	plan.energyContributionSum = energyContributionSum;

	return result;
}

ValidationReport validatePlan(
	  const Plan& _plan
	, double _tolerance
	)
{
	ValidationReport report;
	report.tolerance = _tolerance;
	report.normalizedWeightSum = _plan.normalizedWeightSum;
	report.energyContributionSum = _plan.energyContributionSum;

	if (0 == _plan.sourceWidth
	||  0 == _plan.sourceHeight)
	{
		report.status |= Status::InvalidSize;
	}

	if (0 == _plan.levelCount
	||  kMaxLevels < _plan.levelCount)
	{
		report.status |= Status::InvalidLevelCount;
	}

	if (!isFinite(_plan.threshold)
	||  !isFinite(_plan.softKnee)
	||  !isFinite(_plan.intensity)
	||  !isFinite(_plan.weightSum)
	||  !isFinite(_plan.normalizedWeightSum)
	||  !isFinite(_plan.energyContributionSum)
	||  0.0 > _tolerance)
	{
		report.status |= Status::NonFiniteValue;
	}

	for (uint32_t ii = 0; ii < _plan.levelCount; ++ii)
	{
		const Level& level = _plan.levels[ii];

		if (0 == level.width
		||  0 == level.height
		||  0 == level.pixels
		||  !isFinite(level.weight)
		||  !isFinite(level.normalizedWeight)
		||  !isFinite(level.energyContribution)
		||  0.0f > level.weight
		||  0.0f > level.normalizedWeight)
		{
			report.status |= Status::InvalidWeight;
		}
	}

	if (_plan.hasWeights)
	{
		if (std::abs(1.0 - _plan.normalizedWeightSum) > _tolerance)
		{
			report.status |= Status::WeightSumMismatch;
		}

		if (std::abs(1.0 - _plan.energyContributionSum) > _tolerance)
		{
			report.status |= Status::EnergyMismatch;
		}
	}
	else if (std::abs(_plan.normalizedWeightSum) > _tolerance
	||       std::abs(_plan.energyContributionSum) > _tolerance)
	{
		report.status |= Status::WeightSumMismatch;
	}

	if (Status::Ok == report.status)
	{
		setMessage(report.message, "bloom plan is normalized and valid");
	}
	else if (hasStatus(report.status, Status::WeightSumMismatch) )
	{
		setMessage(report.message, "normalized bloom weights do not sum to one");
	}
	else if (hasStatus(report.status, Status::EnergyMismatch) )
	{
		setMessage(report.message, "normalized bloom energy contributions do not sum to one");
	}
	else
	{
		setMessage(report.message, "bloom plan contains invalid or non-finite values");
	}

	return report;
}

float luminance(float _r, float _g, float _b)
{
	return 0.2126f * _r
	     + 0.7152f * _g
	     + 0.0722f * _b
	     ;
}

float brightPassWeight(
	  float _r
	, float _g
	, float _b
	, float _threshold
	, float _softKnee
	)
{
	if (!isFinite(_r)
	||  !isFinite(_g)
	||  !isFinite(_b)
	||  !isFinite(_threshold)
	||  !isFinite(_softKnee))
	{
		return 0.0f;
	}

	const float lum = luminance(
		  _r > 0.0f ? _r : 0.0f
		, _g > 0.0f ? _g : 0.0f
		, _b > 0.0f ? _b : 0.0f
		);

	if (lum <= _threshold)
	{
		return 0.0f;
	}

	if (0.0f >= _softKnee)
	{
		return 1.0f;
	}

	const float kneeEnd = _threshold + _softKnee;
	if (lum >= kneeEnd)
	{
		return 1.0f;
	}

	const float t = (lum - _threshold) / _softKnee;
	return t * t * (3.0f - 2.0f * t);
}

void brightPass(
	  const float _rgba[4]
	, float _threshold
	, float _softKnee
	, float _outRgba[4]
	)
{
	const float weight = brightPassWeight(
		  _rgba[0]
		, _rgba[1]
		, _rgba[2]
		, _threshold
		, _softKnee
		);

	_outRgba[0] = weight * _rgba[0];
	_outRgba[1] = weight * _rgba[1];
	_outRgba[2] = weight * _rgba[2];
	_outRgba[3] = 1.0f;
}

EnergyReport validateEnergy(
	  const Plan& _plan
	, double _sourceMean
	, const double _levelMean[kMaxLevels]
	, double _tolerance
	)
{
	EnergyReport report;
	report.tolerance = _tolerance;

	if (!isFinite(_sourceMean)
	||  0.0 > _sourceMean
	||  0.0 > _tolerance)
	{
		report.status |= Status::NonFiniteValue;
		setMessage(report.message, "source energy is invalid");
		return report;
	}

	for (uint32_t ii = 0; ii < _plan.levelCount; ++ii)
	{
		if (!isFinite(_levelMean[ii])
		||  0.0 > _levelMean[ii])
		{
			report.status |= Status::NonFiniteValue;
			setMessage(report.message, "level energy is invalid");
			return report;
		}
	}

	if (!_plan.hasWeights)
	{
		report.enabled = false;
		report.expectedEnergy = 0.0;
		report.compositeEnergy = 0.0;
		report.absoluteError = 0.0;
		report.relativeError = 0.0;
		setMessage(report.message, "bloom is disabled by an all-zero weight set");
		return report;
	}

	report.expectedEnergy = double(_plan.intensity) * _sourceMean;

	for (uint32_t ii = 0; ii < _plan.levelCount; ++ii)
	{
		report.compositeEnergy += double(_plan.intensity)
			* double(_plan.levels[ii].normalizedWeight)
			* _levelMean[ii]
			;
	}

	report.absoluteError = std::abs(report.compositeEnergy - report.expectedEnergy);
	report.relativeError = 0.0 < report.expectedEnergy
		? report.absoluteError / report.expectedEnergy
		: report.absoluteError
		;

	if (report.relativeError > _tolerance)
	{
		report.status |= Status::EnergyMismatch;
		setMessage(report.message, "weighted bloom energy differs from the extracted source energy");
	}
	else
	{
		setMessage(report.message, "bloom energy is conserved");
	}

	return report;
}

} // namespace bloom
} // namespace bgfx
