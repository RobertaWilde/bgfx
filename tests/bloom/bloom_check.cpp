/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#include <bgfx/bloom.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace
{

int s_failures = 0;

#define CHECK(_condition) \
	do \
	{ \
		if (!(_condition)) \
		{ \
			std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #_condition); \
			++s_failures; \
		} \
	} while (0)

bool nearEqual(double _a, double _b, double _tolerance = 1e-6)
{
	return std::abs(_a - _b) <= _tolerance;
}

void testThreshold()
{
	using namespace bgfx::bloom;

	CHECK(nearEqual(luminance(0.0f, 0.0f, 0.0f), 0.0) );
	CHECK(nearEqual(luminance(1.0f, 1.0f, 1.0f), 1.0) );
	CHECK(nearEqual(luminance(1.0f, 0.0f, 0.0f), 0.2126) );

	CHECK(0.0f == brightPassWeight(0.00f, 0.00f, 0.00f, 1.0f, 0.1f) );
	CHECK(0.0f == brightPassWeight(0.20f, 0.20f, 0.20f, 0.5f, 0.0f) );
	CHECK(1.0f == brightPassWeight(1.00f, 1.00f, 1.00f, 0.5f, 0.0f) );
	CHECK(1.0f == brightPassWeight(2.00f, 0.20f, 0.20f, 0.5f, 0.0f) );

	const float atThreshold = brightPassWeight(0.5f, 0.5f, 0.5f, 0.5f, 0.2f);
	const float inKnee      = brightPassWeight(0.6f, 0.6f, 0.6f, 0.5f, 0.2f);
	const float pastKnee    = brightPassWeight(0.7f, 0.7f, 0.7f, 0.5f, 0.2f);

	CHECK(nearEqual(atThreshold, 0.0) );
	CHECK(0.0f < inKnee && 1.0f > inKnee);
	CHECK(nearEqual(inKnee, 0.5, 1e-6) );
	CHECK(1.0f == pastKnee);

	const float highThreshold = brightPassWeight(0.6f, 0.6f, 0.6f, 1.0f, 0.2f);
	CHECK(0.0f == highThreshold);

	float rgba[4] = { 2.0f, 1.0f, 0.5f, 1.0f };
	float out[4];
	brightPass(rgba, 1.0f, 0.0f, out);
	CHECK(nearEqual(out[0], 2.0) );
	CHECK(nearEqual(out[1], 1.0) );
	CHECK(nearEqual(out[2], 0.5) );
	CHECK(nearEqual(out[3], 1.0) );

	rgba[0] = 0.01f;
	rgba[1] = 0.01f;
	rgba[2] = 0.01f;
	brightPass(rgba, 0.1f, 0.0f, out);
	CHECK(nearEqual(out[0], 0.0) );
	CHECK(nearEqual(out[1], 0.0) );
	CHECK(nearEqual(out[2], 0.0) );
}

void test4KTable()
{
	using namespace bgfx::bloom;

	Settings settings;
	const PlanResult result = createPlan(settings, 3840, 2160);
	CHECK(result.ok() );

	const Plan& plan = result.plan;
	CHECK(5 == plan.levelCount);
	CHECK(plan.hasWeights);
	CHECK(nearEqual(plan.weightSum, 3.0) );
	CHECK(nearEqual(plan.normalizedWeightSum, 1.0, kDefaultEnergyTolerance) );
	CHECK(nearEqual(plan.energyContributionSum, 1.0, kDefaultEnergyTolerance) );

	CHECK(1920 == plan.levels[0].width && 1080 == plan.levels[0].height);
	CHECK( 960 == plan.levels[1].width &&  540 == plan.levels[1].height);
	CHECK( 480 == plan.levels[2].width &&  270 == plan.levels[2].height);
	CHECK( 240 == plan.levels[3].width &&  135 == plan.levels[3].height);
	CHECK( 120 == plan.levels[4].width &&   68 == plan.levels[4].height);

	CHECK(2   == plan.levels[0].downsampleFactor);
	CHECK(4   == plan.levels[1].downsampleFactor);
	CHECK(8   == plan.levels[2].downsampleFactor);
	CHECK(16  == plan.levels[3].downsampleFactor);
	CHECK(32  == plan.levels[4].downsampleFactor);

	CHECK(nearEqual(plan.levels[0].normalizedWeight, 1.0 / 3.0) );
	CHECK(nearEqual(plan.levels[1].normalizedWeight, 0.75 / 3.0) );
	CHECK(nearEqual(plan.levels[2].normalizedWeight, 0.55 / 3.0) );
	CHECK(nearEqual(plan.levels[3].normalizedWeight, 0.40 / 3.0) );
	CHECK(nearEqual(plan.levels[4].normalizedWeight, 0.30 / 3.0) );

	const ValidationReport report = validatePlan(plan);
	CHECK(report.ok() );
	CHECK(report.ok() );
}

void testLevelCountOne()
{
	using namespace bgfx::bloom;

	Settings settings;
	settings.levelCount = 1;
	settings.weights[0] = 0.25f;

	const PlanResult result = createPlan(settings, 3840, 2160);
	CHECK(result.ok() );

	const Plan& plan = result.plan;
	CHECK(1 == plan.levelCount);
	CHECK(nearEqual(plan.levels[0].normalizedWeight, 1.0) );
	CHECK(nearEqual(plan.levels[0].energyContribution, 1.0) );
	CHECK(nearEqual(plan.normalizedWeightSum, 1.0) );
	CHECK(nearEqual(plan.energyContributionSum, 1.0) );
	CHECK(0 == plan.levels[1].width);

	const double sourceMean = 0.4;
	const double levelMean[kMaxLevels] = { sourceMean, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
	const EnergyReport energy = validateEnergy(plan, sourceMean, levelMean);
	CHECK(energy.ok() );
	CHECK(nearEqual(energy.compositeEnergy, sourceMean) );
}

void testAllWeightsZero()
{
	using namespace bgfx::bloom;

	Settings settings;
	for (uint32_t ii = 0; ii < kMaxLevels; ++ii)
	{
		settings.weights[ii] = 0.0f;
	}

	const PlanResult result = createPlan(settings, 3840, 2160);
	CHECK(result.ok() );

	const Plan& plan = result.plan;
	CHECK(!plan.hasWeights);
	CHECK(nearEqual(plan.weightSum, 0.0) );
	CHECK(nearEqual(plan.normalizedWeightSum, 0.0) );
	CHECK(nearEqual(plan.energyContributionSum, 0.0) );

	for (uint32_t ii = 0; ii < plan.levelCount; ++ii)
	{
		CHECK(0.0f == plan.levels[ii].normalizedWeight);
		CHECK(0.0 == plan.levels[ii].energyContribution);
		CHECK(std::isfinite(plan.levels[ii].normalizedWeight) );
	}

	const ValidationReport report = validatePlan(plan);
	CHECK(report.ok() );

	const double sourceMean = 0.8;
	const double levelMean[kMaxLevels] = { 0.8, 0.8, 0.8, 0.8, 0.8, 0.0, 0.0, 0.0 };
	const EnergyReport energy = validateEnergy(plan, sourceMean, levelMean);
	CHECK(energy.ok() );
	CHECK(!energy.enabled);
	CHECK(nearEqual(energy.compositeEnergy, 0.0) );
	CHECK(nearEqual(energy.expectedEnergy, 0.0) );
}

void testAllBlack()
{
	using namespace bgfx::bloom;

	Settings settings;
	settings.intensity = 2.0f;

	const PlanResult result = createPlan(settings, 3840, 2160);
	CHECK(result.ok() );

	const double levelMean[kMaxLevels] = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
	const EnergyReport energy = validateEnergy(result.plan, 0.0, levelMean);
	CHECK(energy.ok() );
	CHECK(energy.enabled);
	CHECK(nearEqual(energy.expectedEnergy, 0.0) );
	CHECK(nearEqual(energy.compositeEnergy, 0.0) );
	CHECK(nearEqual(energy.absoluteError, 0.0) );
	CHECK(nearEqual(energy.relativeError, 0.0) );

	CHECK(0.0f == brightPassWeight(0.0f, 0.0f, 0.0f, 1.0f, 0.1f) );
}

void testSinglePointHighlight()
{
	using namespace bgfx::bloom;

	Settings settings;
	settings.threshold = 1.0f;
	settings.softKnee = 0.0f;
	settings.intensity = 1.0f;

	const PlanResult result = createPlan(settings, 3840, 2160);
	CHECK(result.ok() );

	const double pixelCount = 3840.0 * 2160.0;
	const double pointLuminance = 64.0;
	const double sourceMean = pointLuminance / pixelCount;
	const double levelMean[kMaxLevels] =
	{
		sourceMean,
		sourceMean,
		sourceMean,
		sourceMean,
		sourceMean,
		0.0,
		0.0,
		0.0,
	};

	const EnergyReport energy = validateEnergy(result.plan, sourceMean, levelMean);
	CHECK(energy.ok() );
	CHECK(energy.enabled);
	CHECK(nearEqual(energy.expectedEnergy, sourceMean, 1e-12) );
	CHECK(nearEqual(energy.compositeEnergy, sourceMean, 1e-12) );
	CHECK(nearEqual(energy.relativeError, 0.0, kDefaultEnergyTolerance) );

	CHECK(1.0f == brightPassWeight(0.0f, 0.0f, 64.0f, 1.0f, 0.0f) );
	CHECK(0.0f == brightPassWeight(0.0f, 0.0f, 0.5f, 1.0f, 0.0f) );
}

void testInvalidInputs()
{
	using namespace bgfx::bloom;

	Settings settings;
	PlanResult result = createPlan(settings, 0, 2160);
	CHECK(hasStatus(result.status, Status::InvalidSize) );

	settings.levelCount = 0;
	result = createPlan(settings, 3840, 2160);
	CHECK(hasStatus(result.status, Status::InvalidLevelCount) );

	settings.levelCount = kMaxLevels + 1;
	result = createPlan(settings, 3840, 2160);
	CHECK(hasStatus(result.status, Status::InvalidLevelCount) );

	settings.levelCount = kDefaultLevelCount;
	settings.threshold = -1.0f;
	result = createPlan(settings, 3840, 2160);
	CHECK(hasStatus(result.status, Status::InvalidThreshold) );

	settings.threshold = 1.0f;
	settings.softKnee = std::numeric_limits<float>::quiet_NaN();
	result = createPlan(settings, 3840, 2160);
	CHECK(hasStatus(result.status, Status::InvalidSoftKnee) );

	settings.softKnee = 0.1f;
	settings.weights[0] = -1.0f;
	result = createPlan(settings, 3840, 2160);
	CHECK(hasStatus(result.status, Status::InvalidWeight) );

	settings.weights[0] = 1.0f;
	Plan plan = createPlan(settings, 3840, 2160).plan;
	plan.normalizedWeightSum = 0.9;
	ValidationReport report = validatePlan(plan);
	CHECK(hasStatus(report.status, Status::WeightSumMismatch) );

	plan.normalizedWeightSum = 1.0;
	plan.levels[0].normalizedWeight = std::numeric_limits<float>::infinity();
	report = validatePlan(plan);
	CHECK(!report.ok() );

	const PlanResult goodPlan = createPlan(settings, 3840, 2160);
	const double levelMean[kMaxLevels] = { 0.5, 0.5, 0.5, 0.5, 0.5, 0.0, 0.0, 0.0 };
	const EnergyReport energy = validateEnergy(goodPlan.plan, 1.0, levelMean);
	CHECK(hasStatus(energy.status, Status::EnergyMismatch) );
}

void testPerformance()
{
	using namespace bgfx::bloom;

	Settings settings;
	const uint32_t iterations = 1000;
	const auto begin = std::chrono::steady_clock::now();

	double checksum = 0.0;
	for (uint32_t ii = 0; ii < iterations; ++ii)
	{
		const PlanResult result = createPlan(settings, 3840, 2160);
		const ValidationReport report = validatePlan(result.plan);
		checksum += report.normalizedWeightSum + double(result.plan.levels[4].energyContribution);
	}

	const auto end = std::chrono::steady_clock::now();
	const double elapsedMs = std::chrono::duration<double, std::milli>(end - begin).count();
	const double perFrameMs = elapsedMs / double(iterations);

	std::printf("4K bloom planner: %.6f [ms/frame] over %u iterations, checksum %.6f\n"
		, perFrameMs
		, iterations
		, checksum
		);

	CHECK(perFrameMs < kFrameBudgetMs);
}

} // namespace

int main(int _argc, char** _argv)
{
	const bool requirePerf = NULL != _argv
		&& 1 < _argc
		&& 0 == std::strcmp(_argv[1], "--require-perf")
		;

	testThreshold();
	test4KTable();
	testLevelCountOne();
	testAllWeightsZero();
	testAllBlack();
	testSinglePointHighlight();
	testInvalidInputs();

	if (requirePerf)
	{
		testPerformance();
	}

	if (0 != s_failures)
	{
		std::printf("%d bloom check(s) failed.\n", s_failures);
		return 1;
	}

	std::printf("bloom checks passed.\n");
	return 0;
}
