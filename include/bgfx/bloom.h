/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#ifndef BGFX_BLOOM_H_HEADER_GUARD
#define BGFX_BLOOM_H_HEADER_GUARD

#include <cstdint>

namespace bgfx
{
namespace bloom
{

/// Maximum number of levels in a bloom chain. Level 0 is the half-resolution
/// bright-pass extraction; each following level halves the resolution again.
constexpr uint32_t kMaxLevels = 8;

/// Default and useful to keep the 4K budget without exposing too many sliders.
constexpr uint32_t kDefaultLevelCount = 5;

/// 4K bloom budget for one frame, in milliseconds.
constexpr double kFrameBudgetMs = 2.0;

constexpr double kDefaultEnergyTolerance = 1e-4;

enum class Status : uint32_t
{
	Ok = 0,
	InvalidSize = 1u << 0,
	InvalidLevelCount = 1u << 1,
	InvalidThreshold = 1u << 2,
	InvalidSoftKnee = 1u << 3,
	InvalidIntensity = 1u << 4,
	InvalidWeight = 1u << 5,
	NonFiniteValue = 1u << 6,
	WeightSumMismatch = 1u << 7,
	EnergyMismatch = 1u << 8,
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

const char* statusName(Status _status);

/// Bloom tuning parameters.
///
/// `threshold` and `softKnee` operate on Rec.709 luminance. With a non-zero
/// knee, a pixel fades from zero to full contribution over
/// `[threshold, threshold + softKnee]`. The source color is scaled as a whole,
/// which preserves hue and avoids the gray veil caused by per-channel
/// subtraction.
struct Settings
{
	float threshold = 1.0f;
	float softKnee = 0.1f;
	float intensity = 1.0f;
	uint32_t levelCount = kDefaultLevelCount;
	float weights[kMaxLevels] =
	{
		1.0f,
		0.75f,
		0.55f,
		0.40f,
		0.30f,
		0.0f,
		0.0f,
		0.0f,
	};
};

/// One row of the mandatory level -> resolution -> weight -> energy table.
///
/// `weight` is the configured value. `normalizedWeight` and
/// `energyContribution` are computed before compositing by dividing by the sum
/// of all active level weights. For an all-zero weight set both values are zero;
/// no division by zero is performed.
struct Level
{
	uint32_t index = 0;
	uint32_t width = 0;
	uint32_t height = 0;

	/// Power-of-two reduction from the source resolution. Level 0 uses 2x.
	uint32_t downsampleFactor = 2;

	/// Number of pixels in this level's render target.
	uint64_t pixels = 0;

	float weight = 0.0f;
	float normalizedWeight = 0.0f;

	/// Expected fraction of the extracted bloom energy routed to this level.
	double energyContribution = 0.0;
};

struct Plan
{
	uint32_t sourceWidth = 0;
	uint32_t sourceHeight = 0;
	uint32_t levelCount = 0;

	float threshold = 0.0f;
	float softKnee = 0.0f;
	float intensity = 0.0f;

	double weightSum = 0.0;
	double normalizedWeightSum = 0.0;
	double energyContributionSum = 0.0;

	/// False when every configured weight is zero. In that case the bloom chain
	/// is a valid no-op and all normalized weights/energy contributions are zero.
	bool hasWeights = false;

	Level levels[kMaxLevels];
};

struct PlanResult
{
	Status status = Status::Ok;
	Plan plan;

	bool ok() const
	{
		return Status::Ok == status;
	}
};

struct ValidationReport
{
	Status status = Status::Ok;
	double normalizedWeightSum = 0.0;
	double energyContributionSum = 0.0;
	double tolerance = kDefaultEnergyTolerance;
	char message[192] = {};

	bool ok() const
	{
		return Status::Ok == status;
	}
};

/// Builds and normalizes the level table for a source resolution.
///
/// Level 0 is extracted directly from the source at half resolution so the
/// 13-tap bright pass doubles as the first downsample. Subsequent levels are
/// ceil(width/2), ceil(height/2) of the previous level and never zero-sized.
PlanResult createPlan(
	  const Settings& _settings
	, uint32_t _sourceWidth
	, uint32_t _sourceHeight
	);

/// Verifies finite values, level dimensions, and normalized sums. An all-zero
/// weight set is valid and reports zero normalized weight/energy sums.
ValidationReport validatePlan(
	  const Plan& _plan
	, double _tolerance = kDefaultEnergyTolerance
	);

/// Rec.709 linear luminance.
float luminance(float _r, float _g, float _b);

/// Returns the bright-pass multiplier for one pixel. The result is in [0,1].
/// Pixels at or below `threshold` return zero. A zero `softKnee` is a hard cut.
float brightPassWeight(
	  float _r
	, float _g
	, float _b
	, float _threshold
	, float _softKnee
	);

/// Applies the luminance threshold while preserving hue.
///
/// The output is `input * brightPassWeight(...)`, with alpha set to 1.0. This
/// specifically avoids a full-screen gray veil: dark pixels become transparent
/// black, and raising the threshold reduces or removes their contribution.
void brightPass(
	  const float _rgba[4]
	, float _threshold
	, float _softKnee
	, float _outRgba[4]
	);

struct EnergyReport
{
	Status status = Status::Ok;
	bool enabled = true;

	double expectedEnergy = 0.0;
	double compositeEnergy = 0.0;
	double absoluteError = 0.0;
	double relativeError = 0.0;
	double tolerance = kDefaultEnergyTolerance;
	char message[192] = {};

	bool ok() const
	{
		return Status::Ok == status;
	}
};

/// Checks energy conservation across the normalized level table.
///
/// `_sourceMean` and `_levelMean[i]` are per-level mean linear-luminance values
/// measured after the downsample. Downsampling preserves the source mean, so a
/// correct chain has every level mean approximately equal to `_sourceMean`.
/// The expected bloom energy is `intensity * sourceMean`; the reconstructed
/// energy is `intensity * sum(normalizedWeight[i] * levelMean[i])`.
///
/// All-zero weights are an intentional disabled bloom chain: the report is
/// valid, `enabled` is false, and the composite energy is zero. An all-black
/// source has expected and composite energy zero and conserves trivially.
EnergyReport validateEnergy(
	  const Plan& _plan
	, double _sourceMean
	, const double _levelMean[kMaxLevels]
	, double _tolerance = kDefaultEnergyTolerance
	);

} // namespace bloom
} // namespace bgfx

#endif // BGFX_BLOOM_H_HEADER_GUARD
