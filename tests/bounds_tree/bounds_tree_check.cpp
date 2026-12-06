#include "bgfx/bounds_tree.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <vector>

using namespace bgfx;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                              \
	do                                                                                                \
	{                                                                                                 \
		if (!(condition))                                                                             \
		{                                                                                             \
			std::printf("CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #condition);                 \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

#define CHECK_EQ(actual, expected)                                                                   \
	do                                                                                                \
	{                                                                                                 \
		const auto checkActual_ = (actual);                                                           \
		const auto checkExpected_ = (expected);                                                       \
		if (!(checkActual_ == checkExpected_))                                                        \
		{                                                                                             \
			std::printf("CHECK_EQ failed %s:%d: %llu != %llu\n",                                     \
				__FILE__, __LINE__,                                                                  \
				static_cast<unsigned long long>(checkActual_),                                       \
				static_cast<unsigned long long>(checkExpected_));                                   \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

#define CHECK_STATUS(expression, expected)                                                           \
	do                                                                                                \
	{                                                                                                 \
		const BoundsTreeStatus checkStatus_ = (expression);                                           \
		if (checkStatus_ != (expected))                                                               \
		{                                                                                             \
			std::printf("CHECK_STATUS failed %s:%d: %s != %s\n",                                      \
				__FILE__, __LINE__,                                                                  \
				boundsTreeStatusName(checkStatus_),                                                  \
				boundsTreeStatusName(expected));                                                     \
			++g_failures;                                                                             \
		}                                                                                             \
	} while (0)

class FastRng
{
public:
	explicit FastRng(uint32_t _seed)
		: m_state(_seed != 0 ? _seed : 0x9e3779b9u)
	{
	}

	uint32_t nextU32()
	{
		m_state = m_state * 1664525u + 1013904223u;
		return m_state;
	}

	float nextFloat(float _minimum, float _maximum)
	{
		const float unit = static_cast<float>(nextU32() >> 8) * (1.0f / 16777216.0f);
		return _minimum + (_maximum - _minimum) * unit;
	}

private:
	uint32_t m_state;
};

double nowMilliseconds()
{
	using namespace std::chrono;
	const int64_t nanosecondCount = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
	return static_cast<double>(nanosecondCount) * 1.0e-6;
}

void collectObjectIds(const BoundsTree& _tree, uint32_t _root, std::vector<uint32_t>& _out)
{
	std::vector<uint32_t> stack;
	stack.push_back(_root);

	while (!stack.empty())
	{
		const uint32_t nodeIndex = stack.back();
		stack.pop_back();
		const BoundsTreeNode& node = _tree.node(nodeIndex);

		if (node.object != BGFX_BOUNDS_INVALID_INDEX)
		{
			_out.push_back(node.object);
		}
		else
		{
			if (node.right != BGFX_BOUNDS_INVALID_INDEX)
			{
				stack.push_back(node.right);
			}
			if (node.left != BGFX_BOUNDS_INVALID_INDEX)
			{
				stack.push_back(node.left);
			}
		}
	}
}

void checkAabbCullConsistency(
	const BoundsTree& _tree,
	const std::vector<Bounds>& _bounds,
	const Bounds& _query)
{
	std::vector<uint32_t> actual = _tree.cullAabb(_query);
	std::vector<uint32_t> expected;

	for (uint32_t id = 0; id < _bounds.size(); ++id)
	{
		if (boundsIntersects(_bounds[id], _query))
		{
			expected.push_back(id);
		}
	}

	std::sort(actual.begin(), actual.end());
	std::sort(expected.begin(), expected.end());

	if (actual != expected)
	{
		std::printf(
			"cull AABB mismatch: query=(%.3f,%.3f,%.3f,%.3f,%.3f,%.3f) actual=%zu expected=%zu\n",
			_query.min[0], _query.min[1], _query.min[2],
			_query.max[0], _query.max[1], _query.max[2],
			actual.size(), expected.size());
		++g_failures;
	}
}

void checkFrustumCullConsistency(
	const BoundsTree& _tree,
	const std::vector<Bounds>& _bounds,
	const BoundsPlane* _planes,
	uint32_t _planeCount)
{
	std::vector<uint32_t> actual = _tree.cullFrustum(_planes, _planeCount);
	std::vector<uint32_t> expected;

	for (uint32_t id = 0; id < _bounds.size(); ++id)
	{
		if (boundsIntersectsPlanes(_bounds[id], _planes, _planeCount))
		{
			expected.push_back(id);
		}
	}

	std::sort(actual.begin(), actual.end());
	std::sort(expected.begin(), expected.end());

	if (actual != expected)
	{
		std::printf("cull frustum mismatch: actual=%zu expected=%zu\n", actual.size(), expected.size());
		++g_failures;
	}
}

std::vector<Bounds> makeCrossSubtreeScene(uint32_t _count, uint32_t _seed)
{
	FastRng rng(_seed);
	std::vector<Bounds> bounds(_count);

	for (uint32_t id = 0; id < _count; ++id)
	{
		const bool leftCluster = (id & 1u) == 0;
		const float centerX = (leftCluster ? -120.0f : 120.0f) + rng.nextFloat(-3.0f, 3.0f);
		const float centerY = static_cast<float>(id % 40u) * 1.5f - 29.25f;
		const float centerZ = rng.nextFloat(-8.0f, 8.0f);
		const float halfX = rng.nextFloat(0.25f, 1.20f);
		const float halfY = rng.nextFloat(0.25f, 1.20f);
		const float halfZ = rng.nextFloat(0.25f, 1.20f);
		bounds[id] = Bounds::fromCenterExtents(centerX, centerY, centerZ, halfX, halfY, halfZ);
	}

	return bounds;
}

void testBasicStructureAndCulling()
{
	constexpr uint32_t objectCount = 16;
	std::vector<Bounds> bounds(objectCount);

	for (uint32_t id = 0; id < objectCount; ++id)
	{
		const float x = static_cast<float>(id % 4u) * 4.0f;
		const float y = static_cast<float>(id / 4u) * 4.0f;
		bounds[id] = Bounds::fromCenterExtents(x, y, 0.0f, 0.25f, 0.25f, 0.25f);
	}

	BoundsTree tree;
	CHECK_STATUS(tree.build(bounds), BoundsTreeStatus::Ok);
	CHECK_EQ(tree.objectCount(), objectCount);
	CHECK_EQ(tree.nodeCount(), 2u * objectCount - 1u);
	CHECK_EQ(tree.root(), 0u);
	CHECK(tree.maxDepthObserved() <= tree.config().maxDepth);
	CHECK(tree.nodes()[0].parent == BGFX_BOUNDS_INVALID_INDEX);

	const BoundsTreeValidationReport report = tree.validate();
	CHECK(report.ok());
	CHECK_EQ(report.reachableNodeCount, tree.nodeCount());

	const Bounds wholeWorld(-100.0f, -100.0f, -100.0f, 100.0f, 100.0f, 100.0f);
	std::vector<uint32_t> visible = tree.cullAabb(wholeWorld);
	CHECK_EQ(visible.size(), objectCount);

	const Bounds originSmall(-0.6f, -0.6f, -0.6f, 0.6f, 0.6f, 0.6f);
	visible = tree.cullAabb(originSmall);
	CHECK_EQ(visible.size(), 1u);
	CHECK_EQ(visible.front(), 0u);

	uint32_t capacityOutput[2] = { BGFX_BOUNDS_INVALID_INDEX, BGFX_BOUNDS_INVALID_INDEX };
	const uint32_t cappedCount = tree.cullAabb(wholeWorld, capacityOutput, 2);
	CHECK_EQ(cappedCount, 2u);

	const BoundsPlane axisFrustum[6] = {
		{  1.0f,  0.0f,  0.0f,  50.0f },
		{ -1.0f,  0.0f,  0.0f,  50.0f },
		{  0.0f,  1.0f,  0.0f,  20.0f },
		{  0.0f, -1.0f,  0.0f,  20.0f },
		{  0.0f,  0.0f,  1.0f,  10.0f },
		{  0.0f,  0.0f, -1.0f, 100.0f },
	};
	checkFrustumCullConsistency(tree, bounds, axisFrustum, 6);
}

void testCrossSubtreeMovement()
{
	constexpr uint32_t objectCount = 2048;
	std::vector<Bounds> bounds = makeCrossSubtreeScene(objectCount, 72104u);

	BoundsTree tree;
	CHECK_STATUS(tree.build(bounds), BoundsTreeStatus::Ok);
	CHECK(tree.validate().ok());

	const uint32_t rootLeft = tree.node(tree.root()).left;
	const uint32_t rootRight = tree.node(tree.root()).right;
	CHECK(rootLeft != BGFX_BOUNDS_INVALID_INDEX);
	CHECK(rootRight != BGFX_BOUNDS_INVALID_INDEX);

	std::vector<uint32_t> leftIds;
	std::vector<uint32_t> rightIds;
	collectObjectIds(tree, rootLeft, leftIds);
	collectObjectIds(tree, rootRight, rightIds);
	CHECK(!leftIds.empty());
	CHECK(!rightIds.empty());

	const uint32_t crossingId = leftIds.front();
	bounds[crossingId] = Bounds::fromCenterExtents(260.0f, 10.0f, 0.0f, 1.0f, 1.0f, 1.0f);
	CHECK_STATUS(tree.updateObject(crossingId, bounds[crossingId]), BoundsTreeStatus::Ok);
	CHECK_STATUS(tree.update(), BoundsTreeStatus::Ok);
	CHECK(tree.lastValidation().ok());
	CHECK(tree.validate().ok());

	const Bounds rightTargetQuery(240.0f, 0.0f, -10.0f, 280.0f, 20.0f, 10.0f);
	checkAabbCullConsistency(tree, bounds, rightTargetQuery);
	const std::vector<uint32_t> rightVisible = tree.cullAabb(rightTargetQuery);
	CHECK(std::find(rightVisible.begin(), rightVisible.end(), crossingId) != rightVisible.end());

	for (uint32_t id = 0; id < objectCount; id += 11u)
	{
		if ((id & 1u) == 0)
		{
			bounds[id] = Bounds::fromCenterExtents(
				210.0f + static_cast<float>(id % 17u) * 0.7f,
				-20.0f + static_cast<float>(id % 23u) * 1.8f,
				static_cast<float>(id % 9u) - 4.0f,
				0.8f, 0.8f, 0.8f);
		}
		else
		{
			bounds[id] = Bounds::fromCenterExtents(
				-210.0f - static_cast<float>(id % 17u) * 0.7f,
				-20.0f + static_cast<float>(id % 23u) * 1.8f,
				static_cast<float>(id % 9u) - 4.0f,
				0.8f, 0.8f, 0.8f);
		}

		CHECK_STATUS(tree.updateObject(id, bounds[id]), BoundsTreeStatus::Ok);
	}

	CHECK_STATUS(tree.update(), BoundsTreeStatus::Ok);
	CHECK(tree.lastValidation().ok());
	CHECK(tree.validate().ok());
	checkAabbCullConsistency(tree, bounds, Bounds(-260.0f, -40.0f, -15.0f, -180.0f, 40.0f, 15.0f));
	checkAabbCullConsistency(tree, bounds, Bounds(180.0f, -40.0f, -15.0f, 260.0f, 40.0f, 15.0f));

	FastRng rng(424242u);
	for (uint32_t frame = 0; frame < 16; ++frame)
	{
		for (uint32_t change = 0; change < 128; ++change)
		{
			const uint32_t id = rng.nextU32() % objectCount;
			bounds[id] = Bounds::fromCenterExtents(
				rng.nextFloat(-320.0f, 320.0f),
				rng.nextFloat(-90.0f, 90.0f),
				rng.nextFloat(-45.0f, 45.0f),
				rng.nextFloat(0.2f, 2.0f),
				rng.nextFloat(0.2f, 2.0f),
				rng.nextFloat(0.2f, 2.0f));
			CHECK_STATUS(tree.updateObject(id, bounds[id]), BoundsTreeStatus::Ok);
		}

		CHECK_STATUS(tree.update(), BoundsTreeStatus::Ok);
		CHECK(tree.lastValidation().ok());
		CHECK(tree.validate().ok());

		for (uint32_t queryIndex = 0; queryIndex < 8; ++queryIndex)
		{
			const Bounds query = Bounds::fromCenterExtents(
				rng.nextFloat(-260.0f, 260.0f),
				rng.nextFloat(-80.0f, 80.0f),
				rng.nextFloat(-40.0f, 40.0f),
				rng.nextFloat(5.0f, 90.0f),
				rng.nextFloat(5.0f, 45.0f),
				rng.nextFloat(3.0f, 25.0f));
			checkAabbCullConsistency(tree, bounds, query);
		}
	}
}

void testDegenerateAndInvalidBounds()
{
	constexpr uint32_t objectCount = 128;
	std::vector<Bounds> bounds(objectCount);

	for (uint32_t id = 0; id < objectCount; ++id)
	{
		const float x = static_cast<float>(id % 16u);
		const float y = static_cast<float>(id / 16u);
		bounds[id] = Bounds::point(x, y, 0.0f);
		CHECK(bounds[id].isDegenerate());
		CHECK(bounds[id].isPoint());
	}

	BoundsTree tree;
	CHECK_STATUS(tree.build(bounds), BoundsTreeStatus::Ok);
	CHECK(tree.validate().ok());

	bounds[0] = Bounds::point(20.0f, 20.0f, 0.0f);
	CHECK_STATUS(tree.updateObject(0, bounds[0]), BoundsTreeStatus::Ok);
	CHECK_STATUS(tree.update(), BoundsTreeStatus::Ok);
	CHECK(tree.validate().ok());

	const Bounds originQuery(-0.1f, -0.1f, -0.1f, 0.1f, 0.1f, 0.1f);
	checkAabbCullConsistency(tree, bounds, originQuery);

	const Bounds inverted(1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f);
	CHECK(!inverted.isValid());
	CHECK_STATUS(tree.updateObject(1, inverted), BoundsTreeStatus::InvalidBounds);

	const float nan = std::numeric_limits<float>::quiet_NaN();
	const Bounds nanBounds(nan, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
	CHECK(!nanBounds.isValid());
	CHECK_STATUS(tree.updateObject(2, nanBounds), BoundsTreeStatus::InvalidBounds);

	const float infinity = std::numeric_limits<float>::infinity();
	const Bounds infiniteBounds(0.0f, 0.0f, 0.0f, infinity, 1.0f, 1.0f);
	CHECK_STATUS(tree.updateObject(3, infiniteBounds), BoundsTreeStatus::InvalidBounds);
	CHECK(tree.stats().invalidUpdates >= 3u);

	CHECK_STATUS(tree.update(), BoundsTreeStatus::Ok);
	CHECK(tree.validate().ok());
	CHECK(tree.object(1).bounds == bounds[1]);
	CHECK(tree.object(2).bounds == bounds[2]);
	CHECK(tree.object(3).bounds == bounds[3]);
}

void testDirtyFlagLossAndRepair()
{
	constexpr uint32_t objectCount = 64;
	std::vector<Bounds> bounds(objectCount);
	for (uint32_t id = 0; id < objectCount; ++id)
	{
		bounds[id] = Bounds::fromCenterExtents(
			static_cast<float>(id % 8u) * 3.0f,
			static_cast<float>(id / 8u) * 3.0f,
			0.0f, 0.5f, 0.5f, 0.5f);
	}

	BoundsTree tree;
	CHECK_STATUS(tree.build(bounds), BoundsTreeStatus::Ok);

	bounds[0] = Bounds::fromCenterExtents(30.0f, 30.0f, 0.0f, 1.0f, 1.0f, 1.0f);
	CHECK_STATUS(tree.updateObject(0, bounds[0]), BoundsTreeStatus::Ok);

	// Simulate lost dirty flags while the depth-bucket work list still contains
	// the leaf. The work list, not the visible flag scan, drives propagation.
	for (BoundsTreeNode& node : tree.nodes())
	{
		node.dirty = false;
	}

	CHECK_STATUS(tree.update(), BoundsTreeStatus::Ok);
	CHECK(tree.lastValidation().ok());
	CHECK(tree.validate().ok());
	CHECK(boundsContains(tree.node(tree.root()).bounds, bounds[0]));

	// Simulate a fully lost parent propagation by moving a leaf and corrupting
	// only the leaf bounds, leaving every ancestor stale.
	constexpr uint32_t corruptedId = 7;
	const Bounds farBounds = Bounds::point(999.0f, 999.0f, 999.0f);
	const uint32_t leafIndex = tree.object(corruptedId).node;
	tree.object(corruptedId).bounds = farBounds;
	tree.node(leafIndex).bounds = farBounds;
	bounds[corruptedId] = farBounds;

	const BoundsTreeValidationReport staleReport = tree.validate();
	CHECK(!staleReport.ok());
	CHECK(staleReport.coverageErrors + staleReport.unionErrors > 0);

	const BoundsTreeValidationReport repairedReport = tree.repair();
	CHECK(repairedReport.ok());
	CHECK(tree.validate().ok());
	checkAabbCullConsistency(tree, bounds, Bounds(998.0f, 998.0f, 998.0f, 1000.0f, 1000.0f, 1000.0f));

	// A stale dirty flag is visible to strict validation and cleared by repair.
	tree.node(tree.root()).dirty = true;
	const BoundsTreeValidationOptions strictOptions{ true, true, 1.0e-6f };
	const BoundsTreeValidationReport dirtyReport = tree.validate(strictOptions);
	CHECK(dirtyReport.dirtyErrors > 0);
	CHECK(!dirtyReport.ok());
	CHECK(tree.repair().ok());
}

void testDepthLimit()
{
	const Bounds eightObjects[8] = {
		Bounds::point(0.0f, 0.0f, 0.0f),
		Bounds::point(1.0f, 0.0f, 0.0f),
		Bounds::point(0.0f, 1.0f, 0.0f),
		Bounds::point(1.0f, 1.0f, 0.0f),
		Bounds::point(0.0f, 0.0f, 1.0f),
		Bounds::point(1.0f, 0.0f, 1.0f),
		Bounds::point(0.0f, 1.0f, 1.0f),
		Bounds::point(1.0f, 1.0f, 1.0f),
	};

	BoundsTreeConfig shallowConfig;
	shallowConfig.maxDepth = 1;
	BoundsTree shallowTree(shallowConfig);
	CHECK_STATUS(shallowTree.build(eightObjects, 8), BoundsTreeStatus::DepthLimitExceeded);
	CHECK_EQ(shallowTree.nodeCount(), 0u);
	CHECK_EQ(shallowTree.objectCount(), 0u);

	const Bounds twoObjects[2] = {
		Bounds::point(0.0f, 0.0f, 0.0f),
		Bounds::point(1.0f, 1.0f, 1.0f),
	};
	BoundsTree boundaryTree(shallowConfig);
	CHECK_STATUS(boundaryTree.build(twoObjects, 2), BoundsTreeStatus::Ok);
	CHECK(boundaryTree.validate().ok());
	CHECK_EQ(boundaryTree.maxDepthObserved(), 1u);

	BoundsTreeConfig rootOnlyConfig;
	rootOnlyConfig.maxDepth = 0;
	BoundsTree rootOnlyTree(rootOnlyConfig);
	CHECK_STATUS(rootOnlyTree.build(&eightObjects[0], 1), BoundsTreeStatus::Ok);
	CHECK(rootOnlyTree.validate().ok());
	CHECK_EQ(rootOnlyTree.maxDepthObserved(), 0u);

	BoundsTree rootOnlyFailureTree(rootOnlyConfig);
	CHECK_STATUS(rootOnlyFailureTree.build(twoObjects, 2), BoundsTreeStatus::DepthLimitExceeded);

	BoundsTree normalTree;
	CHECK_STATUS(normalTree.build(eightObjects, 8), BoundsTreeStatus::Ok);
	const uint32_t leafIndex = normalTree.object(0).node;
	normalTree.node(leafIndex).depth = 100;
	const BoundsTreeValidationReport corruptedDepth = normalTree.validate();
	CHECK(corruptedDepth.depthErrors > 0);
	CHECK(!corruptedDepth.ok());
}

struct Percentiles
{
	double minimum = 0.0;
	double median = 0.0;
	double p95 = 0.0;
	double maximum = 0.0;
};

Percentiles summarize(std::vector<double> _values)
{
	std::sort(_values.begin(), _values.end());
	Percentiles result;
	result.minimum = _values.front();
	result.median = _values[_values.size() / 2];
	result.p95 = _values[static_cast<size_t>(_values.size() * 95u / 100u)];
	result.maximum = _values.back();
	return result;
}

void printPercentiles(const char* _name, const Percentiles& _percentiles)
{
	std::printf(
		"%-28s min=%7.4f ms median=%7.4f ms p95=%7.4f ms max=%7.4f ms\n",
		_name,
		_percentiles.minimum,
		_percentiles.median,
		_percentiles.p95,
		_percentiles.maximum);
}

bool runPerformanceBenchmark(bool _requireBudget)
{
	constexpr uint32_t objectCount = 100000;
	constexpr double budgetMilliseconds = 2.0;

	std::vector<Bounds> frameA(objectCount);
	std::vector<Bounds> frameB(objectCount);

	for (uint32_t id = 0; id < objectCount; ++id)
	{
		const float x = static_cast<float>(id % 100u) * 2.0f - 99.0f;
		const float y = static_cast<float>((id / 100u) % 100u) * 2.0f - 99.0f;
		const float z = static_cast<float>(id / 10000u) * 10.0f - 45.0f;
		const float halfSize = 0.25f + static_cast<float>(id % 7u) * 0.03f;

		frameA[id] = Bounds::fromCenterExtents(x, y, z, halfSize, halfSize, halfSize);
		frameB[id] = Bounds::fromCenterExtents(
			x + 1.5f + static_cast<float>(id % 13u) * 0.01f,
			y - 1.0f + static_cast<float>(id % 11u) * 0.01f,
			z + 0.5f + static_cast<float>(id % 5u) * 0.02f,
			halfSize, halfSize, halfSize);
	}

	BoundsTreeConfig config;
	config.validateAfterUpdate = true;
	BoundsTree tree(config);
	CHECK_STATUS(tree.build(frameA), BoundsTreeStatus::Ok);
	CHECK(tree.validate().ok());

	constexpr uint32_t warmupFrames = 12;
	for (uint32_t frame = 0; frame < warmupFrames; ++frame)
	{
		const std::vector<Bounds>& frameBounds = (frame & 1u) ? frameB : frameA;
		CHECK_STATUS(tree.updateObjects(frameBounds.data(), objectCount), BoundsTreeStatus::Ok);
		CHECK_STATUS(tree.update(), BoundsTreeStatus::Ok);
	}

	constexpr uint32_t measuredFrames = 121;
	std::vector<double> submitTimes;
	std::vector<double> updateTimes;
	std::vector<double> totalTimes;
	submitTimes.reserve(measuredFrames);
	updateTimes.reserve(measuredFrames);
	totalTimes.reserve(measuredFrames);

	for (uint32_t frame = 0; frame < measuredFrames; ++frame)
	{
		const std::vector<Bounds>& frameBounds = (frame & 1u) ? frameB : frameA;

		const double submitStart = nowMilliseconds();
		const BoundsTreeStatus submitStatus = tree.updateObjects(frameBounds.data(), objectCount);
		const double submitEnd = nowMilliseconds();
		const BoundsTreeStatus updateStatus = tree.update();
		const double updateEnd = nowMilliseconds();

		CHECK_STATUS(submitStatus, BoundsTreeStatus::Ok);
		CHECK_STATUS(updateStatus, BoundsTreeStatus::Ok);

		submitTimes.push_back(submitEnd - submitStart);
		updateTimes.push_back(updateEnd - submitEnd);
		totalTimes.push_back(updateEnd - submitStart);
	}

	const Percentiles submitPercentiles = summarize(submitTimes);
	const Percentiles updatePercentiles = summarize(updateTimes);
	const Percentiles totalPercentiles = summarize(totalTimes);

	const Bounds wholeWorld(-1000.0f, -1000.0f, -1000.0f, 1000.0f, 1000.0f, 1000.0f);
	const std::vector<uint32_t> allVisible = tree.cullAabb(wholeWorld);
	const BoundsTreeValidationReport finalReport = tree.validate();

	std::vector<double> validationTimes;
	validationTimes.reserve(51);
	for (uint32_t sample = 0; sample < 51; ++sample)
	{
		const double start = nowMilliseconds();
		const BoundsTreeValidationReport validationReport = tree.validate();
		validationTimes.push_back(nowMilliseconds() - start);
		CHECK(validationReport.ok());
	}
	const Percentiles validationPercentiles = summarize(validationTimes);

	std::printf("\n[bench] %u objects, all objects move each frame; dirty refit + affected coverage check\n", objectCount);
	printPercentiles("submit bounds", submitPercentiles);
	printPercentiles("update()+coverage", updatePercentiles);
	printPercentiles("submit+update", totalPercentiles);
	printPercentiles("full validate()", validationPercentiles);
	std::printf("[bench] nodes=%u processed=%llu visible=%zu validationOk=%s rootMin=(%.2f,%.2f,%.2f) rootMax=(%.2f,%.2f,%.2f)\n",
		tree.nodeCount(),
	static_cast<unsigned long long>(tree.stats().processedNodes),
	allVisible.size(),
	finalReport.ok() ? "yes" : "no",
	tree.node(tree.root()).bounds.min[0],
	tree.node(tree.root()).bounds.min[1],
	tree.node(tree.root()).bounds.min[2],
	tree.node(tree.root()).bounds.max[0],
	tree.node(tree.root()).bounds.max[1],
	tree.node(tree.root()).bounds.max[2]);

	// Sparse-update benchmark: 100 changed objects out of 100,000.
	constexpr uint32_t sparseCount = 100;
	std::vector<uint32_t> sparseIds(sparseCount);
	std::vector<Bounds> sparseA(sparseCount);
	std::vector<Bounds> sparseB(sparseCount);
	for (uint32_t index = 0; index < sparseCount; ++index)
	{
		sparseIds[index] = index * (objectCount / sparseCount);
		sparseA[index] = Bounds::fromCenterExtents(
			static_cast<float>(sparseIds[index] % 100u) * 2.0f - 99.0f,
			static_cast<float>((sparseIds[index] / 100u) % 100u) * 2.0f - 99.0f,
			static_cast<float>(sparseIds[index] / 10000u) * 10.0f - 45.0f,
			0.5f, 0.5f, 0.5f);
		sparseB[index] = Bounds::fromCenterExtents(
			sparseA[index].min[0] + 2.0f,
			sparseA[index].min[1] + 1.0f,
			sparseA[index].min[2] + 0.5f,
			0.7f, 0.7f, 0.7f);
	}

	for (uint32_t frame = 0; frame < 20; ++frame)
	{
		const std::vector<Bounds>& sparseBounds = (frame & 1u) ? sparseB : sparseA;
		CHECK_STATUS(tree.updateObjects(sparseBounds.data(), sparseCount, sparseIds.data()), BoundsTreeStatus::Ok);
		CHECK_STATUS(tree.update(), BoundsTreeStatus::Ok);
	}

	std::vector<double> sparseTimes;
	sparseTimes.reserve(201);
	for (uint32_t frame = 0; frame < 201; ++frame)
	{
		const std::vector<Bounds>& sparseBounds = (frame & 1u) ? sparseB : sparseA;
		const double start = nowMilliseconds();
		CHECK_STATUS(tree.updateObjects(sparseBounds.data(), sparseCount, sparseIds.data()), BoundsTreeStatus::Ok);
		CHECK_STATUS(tree.update(), BoundsTreeStatus::Ok);
		sparseTimes.push_back(nowMilliseconds() - start);
	}

	const Percentiles sparsePercentiles = summarize(sparseTimes);
	std::printf("\n[bench] sparse: %u changed objects / %u total, dirty-path refit + coverage\n", sparseCount, objectCount);
	printPercentiles("sparse submit+update", sparsePercentiles);

	const bool updateBudgetPassed = updatePercentiles.median <= budgetMilliseconds;
	const bool endToEndBudgetPassed = totalPercentiles.median <= budgetMilliseconds;
	std::printf("[bench] 2 ms tree.update() median budget: %s (median=%.4f ms)\n",
		updateBudgetPassed ? "PASS" : "FAIL",
		updatePercentiles.median);
	std::printf("[bench] 2 ms submit+update median budget: %s (median=%.4f ms)\n",
		endToEndBudgetPassed ? "PASS" : "FAIL",
		totalPercentiles.median);

	const bool budgetPassed = updateBudgetPassed && endToEndBudgetPassed;
	std::printf("[bench] performance gate: %s\n", budgetPassed ? "PASS" : "FAIL");

	if (_requireBudget && !budgetPassed)
	{
		++g_failures;
	}

	return budgetPassed;
}

} // namespace

int main(int argc, char** argv)
{
	bool runBenchmark = true;
	bool requirePerformanceBudget = false;

	for (int index = 1; index < argc; ++index)
	{
		if (std::strcmp(argv[index], "--test-only") == 0)
		{
			runBenchmark = false;
		}
		else if (std::strcmp(argv[index], "--require-perf") == 0)
		{
			requirePerformanceBudget = true;
		}
		else
		{
			std::printf("usage: %s [--test-only] [--require-perf]\n", argv[0]);
			return 2;
		}
	}

	testBasicStructureAndCulling();
	testCrossSubtreeMovement();
	testDegenerateAndInvalidBounds();
	testDirtyFlagLossAndRepair();
	testDepthLimit();

	if (g_failures != 0)
	{
		std::printf("\nBOUNDS TREE CHECK FAILED: %d failure(s)\n", g_failures);
		return 1;
	}

	if (runBenchmark)
	{
		runPerformanceBenchmark(requirePerformanceBudget);
	}

	if (g_failures != 0)
	{
		std::printf("\nBOUNDS TREE CHECK FAILED: %d failure(s)\n", g_failures);
		return 1;
	}

	std::printf("\nBOUNDS TREE CHECK PASSED\n");
	return 0;
}
