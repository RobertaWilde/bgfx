#include "bgfx/bounds_tree.h"

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <vector>

namespace bgfx
{

const char* boundsTreeStatusName(BoundsTreeStatus _status)
{
	switch (_status)
	{
	case BoundsTreeStatus::Ok:                return "Ok";
	case BoundsTreeStatus::NoObjects:          return "NoObjects";
	case BoundsTreeStatus::InvalidConfig:      return "InvalidConfig";
	case BoundsTreeStatus::InvalidBounds:      return "InvalidBounds";
	case BoundsTreeStatus::InvalidObject:      return "InvalidObject";
	case BoundsTreeStatus::DepthLimitExceeded: return "DepthLimitExceeded";
	case BoundsTreeStatus::TreeCorrupt:        return "TreeCorrupt";
	case BoundsTreeStatus::ValidationFailed:   return "ValidationFailed";
	}

	return "Unknown";
}

namespace
{

float boundsCenter(const Bounds& _bounds, uint32_t _axis)
{
	return _bounds.min[_axis] + (_bounds.max[_axis] - _bounds.min[_axis]) * 0.5f;
}

Bounds rangeBounds(const Bounds* _bounds, const std::vector<uint32_t>& _ids, uint32_t _begin, uint32_t _end)
{
	Bounds result = _bounds[_ids[_begin]];

	for (uint32_t index = _begin + 1; index < _end; ++index)
	{
		result = boundsUnion(result, _bounds[_ids[index]]);
	}

	return result;
}

uint32_t largestAxis(const Bounds& _bounds)
{
	uint32_t axis = 0;
	float largestExtent = _bounds.max[0] - _bounds.min[0];

	for (uint32_t candidate = 1; candidate < 3; ++candidate)
	{
		const float extent = _bounds.max[candidate] - _bounds.min[candidate];
		if (extent > largestExtent)
		{
			largestExtent = extent;
			axis = candidate;
		}
	}

	return axis;
}

bool boundsEqualWithTolerance(const Bounds& _a, const Bounds& _b, float _tolerance)
{
	for (uint32_t axis = 0; axis < 3; ++axis)
	{
		const float scale = std::max(
			1.0f,
			std::max(std::fabs(_a.min[axis]), std::fabs(_b.min[axis]))
			);
		const float epsilon = _tolerance * scale;

		if (std::fabs(_a.min[axis] - _b.min[axis]) > epsilon
		||  std::fabs(_a.max[axis] - _b.max[axis]) > epsilon)
		{
			return false;
		}
	}

	return true;
}

struct BoundsTreeBuilder
{
	const Bounds* bounds;
	uint32_t maxDepth;
	std::vector<BoundsTreeObject>* objects;
	std::vector<BoundsTreeNode>* nodes;
	std::vector<uint32_t>* bottomUpOrder;
	BoundsTreeStatus status = BoundsTreeStatus::Ok;

	BoundsTreeStatus build(uint32_t _count)
	{
		std::vector<uint32_t> ids(_count);
		std::iota(ids.begin(), ids.end(), 0u);

		objects->resize(_count);
		nodes->reserve(static_cast<size_t>(_count) * 2u);
		bottomUpOrder->reserve(static_cast<size_t>(_count) * 2u);

		(void)buildRange(ids, 0, _count, 0, BGFX_BOUNDS_INVALID_INDEX);
		return status;
	}

	uint32_t buildRange(
		std::vector<uint32_t>& _ids,
		uint32_t _begin,
		uint32_t _end,
		uint32_t _depth,
		uint32_t _parent)
	{
		if (_depth > maxDepth)
		{
			status = BoundsTreeStatus::DepthLimitExceeded;
			return BGFX_BOUNDS_INVALID_INDEX;
		}

		const uint32_t index = static_cast<uint32_t>(nodes->size());
		nodes->push_back(BoundsTreeNode{});
		(*nodes)[index].parent = _parent;
		(*nodes)[index].depth = _depth;

		const uint32_t count = _end - _begin;
		if (count == 1)
		{
			const uint32_t objectId = _ids[_begin];
			(*nodes)[index].object = objectId;
			(*nodes)[index].bounds = bounds[objectId];
			(*objects)[objectId].bounds = bounds[objectId];
			(*objects)[objectId].node = index;
			bottomUpOrder->push_back(index);
			return index;
		}

		const Bounds range = rangeBounds(bounds, _ids, _begin, _end);
		const uint32_t axis = largestAxis(range);
		const uint32_t middle = _begin + count / 2u;

		std::nth_element(
			_ids.begin() + static_cast<std::ptrdiff_t>(_begin),
			_ids.begin() + static_cast<std::ptrdiff_t>(middle),
			_ids.begin() + static_cast<std::ptrdiff_t>(_end),
			[&](uint32_t _left, uint32_t _right)
			{
				const float leftCenter = boundsCenter(bounds[_left], axis);
				const float rightCenter = boundsCenter(bounds[_right], axis);
				if (leftCenter != rightCenter)
				{
					return leftCenter < rightCenter;
				}

				return _left < _right;
			}
			);

		const uint32_t left = buildRange(_ids, _begin, middle, _depth + 1u, index);
		if (status != BoundsTreeStatus::Ok)
		{
			return BGFX_BOUNDS_INVALID_INDEX;
		}

		const uint32_t right = buildRange(_ids, middle, _end, _depth + 1u, index);
		if (status != BoundsTreeStatus::Ok)
		{
			return BGFX_BOUNDS_INVALID_INDEX;
		}

		BoundsTreeNode& node = (*nodes)[index];
		node.left = left;
		node.right = right;
		node.bounds = boundsUnion((*nodes)[left].bounds, (*nodes)[right].bounds);
		bottomUpOrder->push_back(index);
		return index;
	}
};

} // namespace

BoundsTree::BoundsTree()
	: m_config(BoundsTreeConfig{})
{
}

BoundsTree::BoundsTree(const BoundsTreeConfig& _config)
	: m_config(_config)
{
}

BoundsTreeStatus BoundsTree::build(const Bounds* _bounds, uint32_t _count)
{
	if (_bounds == nullptr || _count == 0)
	{
		return BoundsTreeStatus::NoObjects;
	}

	if (m_config.maxDepth > BGFX_BOUNDS_MAX_CONFIG_DEPTH)
	{
		return BoundsTreeStatus::InvalidConfig;
	}

	for (uint32_t index = 0; index < _count; ++index)
	{
		if (!_bounds[index].isValid())
		{
			return BoundsTreeStatus::InvalidBounds;
		}
	}

	std::vector<BoundsTreeObject> objects;
	std::vector<BoundsTreeNode> nodes;
	std::vector<uint32_t> bottomUpOrder;

	BoundsTreeBuilder builder{
		_bounds,
		m_config.maxDepth,
		&objects,
		&nodes,
		&bottomUpOrder
	};

	const BoundsTreeStatus status = builder.build(_count);
	if (status != BoundsTreeStatus::Ok)
	{
		return status;
	}

	m_objects = std::move(objects);
	m_nodes = std::move(nodes);
	m_bottomUpOrder = std::move(bottomUpOrder);
	m_dirtyByDepth.assign(static_cast<size_t>(m_config.maxDepth) + 1u, std::vector<uint32_t>{});
	m_lastReport = BoundsTreeValidationReport{};
	m_stats = BoundsTreeStats{};
	m_root = 0;
	m_maxDepth = 0;
	m_dirtyCount = 0;
	m_dirtyLeafCount = 0;
	m_fullRefitPending = false;

	for (const BoundsTreeNode& node : m_nodes)
	{
		m_maxDepth = std::max(m_maxDepth, node.depth);
	}

	return BoundsTreeStatus::Ok;
}

BoundsTreeStatus BoundsTree::build(const std::vector<Bounds>& _bounds)
{
	return build(_bounds.data(), static_cast<uint32_t>(_bounds.size()));
}

void BoundsTree::clearDirtyQueues()
{
	for (std::vector<uint32_t>& bucket : m_dirtyByDepth)
	{
		bucket.clear();
	}

	m_dirtyCount = 0;
	m_dirtyLeafCount = 0;
}

void BoundsTree::queueNode(uint32_t _index)
{
	BoundsTreeNode& node = m_nodes[_index];
	if (!node.dirty)
	{
		node.dirty = true;
		m_dirtyByDepth[node.depth].push_back(_index);
		++m_dirtyCount;
		if (node.object != BGFX_BOUNDS_INVALID_INDEX)
		{
			++m_dirtyLeafCount;
		}
		++m_stats.dirtyMarks;
	}
}

void BoundsTree::recomputeNode(uint32_t _index)
{
	BoundsTreeNode& node = m_nodes[_index];
	if (node.object != BGFX_BOUNDS_INVALID_INDEX)
	{
		node.bounds = m_objects[node.object].bounds;
	}
	else
	{
		node.bounds = boundsUnion(m_nodes[node.left].bounds, m_nodes[node.right].bounds);
	}
}

BoundsTreeStatus BoundsTree::updateObject(uint32_t _objectId, const Bounds& _bounds)
{
	if (_objectId >= m_objects.size())
	{
		return BoundsTreeStatus::InvalidObject;
	}

	if (!_bounds.isValid())
	{
		++m_stats.invalidUpdates;
		return BoundsTreeStatus::InvalidBounds;
	}

	BoundsTreeObject& object = m_objects[_objectId];
	if (_bounds == object.bounds)
	{
		return BoundsTreeStatus::Ok;
	}

	const uint32_t leafIndex = object.node;
	if (leafIndex >= m_nodes.size()
	||  m_nodes[leafIndex].object != _objectId)
	{
		return BoundsTreeStatus::TreeCorrupt;
	}

	object.bounds = _bounds;
	m_nodes[leafIndex].bounds = _bounds;
	queueNode(leafIndex);
	++m_stats.objectUpdates;
	return BoundsTreeStatus::Ok;
}

BoundsTreeStatus BoundsTree::updateObjects(const Bounds* _bounds, uint32_t _count, const uint32_t* _ids)
{
	if (_bounds == nullptr || _count == 0)
	{
		return BoundsTreeStatus::Ok;
	}

	for (uint32_t index = 0; index < _count; ++index)
	{
		const uint32_t objectId = _ids != nullptr ? _ids[index] : index;
		if (objectId >= m_objects.size())
		{
			return BoundsTreeStatus::InvalidObject;
		}

		if (!_bounds[index].isValid())
		{
			++m_stats.invalidUpdates;
			return BoundsTreeStatus::InvalidBounds;
		}
	}

	if (_ids == nullptr && _count == m_objects.size())
	{
		for (uint32_t objectId = 0; objectId < _count; ++objectId)
		{
			BoundsTreeObject& object = m_objects[objectId];
			object.bounds = _bounds[objectId];
			m_nodes[object.node].bounds = _bounds[objectId];
		}

		m_fullRefitPending = true;
		m_stats.objectUpdates += _count;
		m_stats.batchUpdates += _count;
		return BoundsTreeStatus::Ok;
	}

	for (uint32_t index = 0; index < _count; ++index)
	{
		const uint32_t objectId = _ids != nullptr ? _ids[index] : index;
		BoundsTreeObject& object = m_objects[objectId];
		const Bounds& bounds = _bounds[index];

		if (bounds == object.bounds)
		{
			continue;
		}

		const uint32_t leafIndex = object.node;
		object.bounds = bounds;
		m_nodes[leafIndex].bounds = bounds;
		queueNode(leafIndex);
		++m_stats.objectUpdates;
	}

	m_stats.batchUpdates += _count;
	return BoundsTreeStatus::Ok;
}

BoundsTreeStatus BoundsTree::markDirty(uint32_t _nodeIndex)
{
	if (_nodeIndex >= m_nodes.size()
	||  m_nodes[_nodeIndex].depth >= m_dirtyByDepth.size())
	{
		return BoundsTreeStatus::TreeCorrupt;
	}

	queueNode(_nodeIndex);
	return BoundsTreeStatus::Ok;
}

BoundsTreeStatus BoundsTree::update()
{
	if (m_nodes.empty())
	{
		return BoundsTreeStatus::NoObjects;
	}

	if (m_fullRefitPending || m_dirtyLeafCount == m_objects.size())
	{
		m_fullRefitPending = false;
		uint64_t processedNodes = 0;

		for (uint32_t nodeIndex : m_bottomUpOrder)
		{
			BoundsTreeNode& node = m_nodes[nodeIndex];
			if (node.object == BGFX_BOUNDS_INVALID_INDEX)
			{
				recomputeNode(nodeIndex);
			}
			node.dirty = false;
			++processedNodes;
		}

		clearDirtyQueues();
		m_stats.processedNodes += processedNodes;

		if (m_config.validateAfterUpdate)
		{
			m_lastReport = checkAffectedCoverage(
				m_bottomUpOrder.data(),
				static_cast<uint32_t>(m_bottomUpOrder.size()));

			if (!m_lastReport.ok())
			{
				return BoundsTreeStatus::ValidationFailed;
			}
		}

		return BoundsTreeStatus::Ok;
	}

	if (m_dirtyCount == 0)
	{
		return BoundsTreeStatus::Ok;
	}

	uint64_t processedNodes = 0;
	uint64_t propagationSteps = 0;
	const int32_t maximumDepth = static_cast<int32_t>(m_dirtyByDepth.size()) - 1;

	const bool collectAffected = m_config.validateAfterUpdate;
	if (collectAffected && m_affectedScratch.capacity() < m_nodes.size())
	{
		m_affectedScratch.reserve(m_nodes.size());
	}
	if (collectAffected)
	{
		m_affectedScratch.clear();
	}

	for (int32_t depth = maximumDepth; depth >= 0; --depth)
	{
		std::vector<uint32_t>& bucket = m_dirtyByDepth[static_cast<size_t>(depth)];

		for (uint32_t entryIndex = 0; entryIndex < bucket.size(); ++entryIndex)
		{
			const uint32_t nodeIndex = bucket[entryIndex];
			if (nodeIndex >= m_nodes.size())
			{
				continue;
			}

			recomputeNode(nodeIndex);
			m_nodes[nodeIndex].dirty = false;
			++processedNodes;
			if (collectAffected)
			{
				m_affectedScratch.push_back(nodeIndex);
			}

			const uint32_t parentIndex = m_nodes[nodeIndex].parent;
			if (parentIndex != BGFX_BOUNDS_INVALID_INDEX && parentIndex < m_nodes.size())
			{
				const BoundsTreeNode& parent = m_nodes[parentIndex];
				if (parent.depth < static_cast<uint32_t>(depth)
				&&  parent.depth < m_dirtyByDepth.size())
				{
					if (!parent.dirty)
					{
						queueNode(parentIndex);
						++propagationSteps;
					}
				}
			}
		}

		bucket.clear();
	}

	clearDirtyQueues();
	m_stats.processedNodes += processedNodes;
	m_stats.propagationSteps += propagationSteps;

	if (m_config.validateAfterUpdate)
	{
		m_lastReport = checkAffectedCoverage(
			m_affectedScratch.data(),
			static_cast<uint32_t>(m_affectedScratch.size()));

		if (!m_lastReport.ok())
		{
			return BoundsTreeStatus::ValidationFailed;
		}
	}

	return BoundsTreeStatus::Ok;
}

BoundsTreeStatus BoundsTree::updateAndValidate(BoundsTreeValidationReport* _report)
{
	const BoundsTreeStatus status = update();
	if (status != BoundsTreeStatus::Ok)
	{
		if (_report != nullptr)
		{
			*_report = m_lastReport;
		}
		return status;
	}

	m_lastReport = validate(BoundsTreeValidationOptions{
		true,
		true,
		m_config.tolerance
	});

	if (_report != nullptr)
	{
		*_report = m_lastReport;
	}

	return m_lastReport.ok() ? BoundsTreeStatus::Ok : BoundsTreeStatus::ValidationFailed;
}

BoundsTreeValidationReport BoundsTree::checkAffectedCoverage(const uint32_t* _indices, uint32_t _count) const
{
	BoundsTreeValidationReport report;
	report.nodeCount = static_cast<uint32_t>(m_nodes.size());
	report.objectCount = static_cast<uint32_t>(m_objects.size());

	for (uint32_t entry = 0; entry < _count; ++entry)
	{
		const uint32_t nodeIndex = _indices[entry];
		if (nodeIndex >= m_nodes.size())
		{
			++report.childLinkErrors;
			continue;
		}

		const BoundsTreeNode& node = m_nodes[nodeIndex];
		if (node.object != BGFX_BOUNDS_INVALID_INDEX)
		{
			if (node.object >= m_objects.size()
			||  node.bounds != m_objects[node.object].bounds)
			{
				++report.objectLinkErrors;
				++report.unionErrors;
			}
			continue;
		}

		if (node.left >= m_nodes.size() || node.right >= m_nodes.size())
		{
			++report.childLinkErrors;
			continue;
		}

		if (!boundsContains(node.bounds, m_nodes[node.left].bounds)
		||  !boundsContains(node.bounds, m_nodes[node.right].bounds))
		{
			++report.coverageErrors;
		}
	}

	return report;
}

BoundsTreeValidationReport BoundsTree::validate(const BoundsTreeValidationOptions& _options) const
{
	BoundsTreeValidationReport report;
	report.nodeCount = static_cast<uint32_t>(m_nodes.size());
	report.objectCount = static_cast<uint32_t>(m_objects.size());

	if (m_nodes.empty())
	{
		return report;
	}

	uint32_t root = m_root;
	for (uint32_t index = 0; index < m_nodes.size(); ++index)
	{
		if (m_nodes[index].parent == BGFX_BOUNDS_INVALID_INDEX)
		{
			++report.rootCount;
			if (m_root == BGFX_BOUNDS_INVALID_INDEX)
			{
				root = index;
			}
		}
	}

	if (m_root >= m_nodes.size())
	{
		++report.parentLinkErrors;
		if (report.rootCount != 0)
		{
			for (uint32_t index = 0; index < m_nodes.size(); ++index)
			{
				if (m_nodes[index].parent == BGFX_BOUNDS_INVALID_INDEX)
				{
					root = index;
					break;
				}
			}
		}
	}

	m_validationVisited.assign(m_nodes.size(), 0);
	m_validationStack.clear();
	m_validationStack.reserve(64);
	std::vector<uint8_t>& visited = m_validationVisited;
	std::vector<uint32_t>& stack = m_validationStack;
	if (root < m_nodes.size())
	{
		stack.push_back(root);
	}

	while (!stack.empty())
	{
		const uint32_t nodeIndex = stack.back();
		stack.pop_back();

		if (nodeIndex >= m_nodes.size() || visited[nodeIndex])
		{
			continue;
		}

		visited[nodeIndex] = 1;
		++report.reachableNodeCount;

		const BoundsTreeNode& node = m_nodes[nodeIndex];
		if (node.object == BGFX_BOUNDS_INVALID_INDEX)
		{
			if (node.left < m_nodes.size())
			{
				stack.push_back(node.left);
			}
			if (node.right < m_nodes.size())
			{
				stack.push_back(node.right);
			}
		}
	}

	for (uint32_t nodeIndex = 0; nodeIndex < m_nodes.size(); ++nodeIndex)
	{
		const BoundsTreeNode& node = m_nodes[nodeIndex];
		report.maxDepth = std::max(report.maxDepth, node.depth);

		if (node.dirty)
		{
			++report.dirtyNodeCount;
			if (_options.requireClean)
			{
				++report.dirtyErrors;
			}
		}

		if (!node.bounds.isValid())
		{
			++report.invalidBoundsErrors;
		}

		if (node.depth > m_config.maxDepth)
		{
			++report.depthErrors;
		}

		if (node.parent == BGFX_BOUNDS_INVALID_INDEX)
		{
			if (nodeIndex != m_root || node.depth != 0)
			{
				++report.parentLinkErrors;
			}
		}
		else
		{
			if (node.parent >= m_nodes.size())
			{
				++report.parentLinkErrors;
			}
			else
			{
				const BoundsTreeNode& parent = m_nodes[node.parent];
				if (parent.left != nodeIndex && parent.right != nodeIndex)
				{
					++report.parentLinkErrors;
				}

				if (node.depth != parent.depth + 1u)
				{
					++report.depthErrors;
				}
			}
		}

		if (node.object != BGFX_BOUNDS_INVALID_INDEX)
		{
			if (node.left != BGFX_BOUNDS_INVALID_INDEX
			||  node.right != BGFX_BOUNDS_INVALID_INDEX)
			{
				++report.childLinkErrors;
			}

			if (node.object >= m_objects.size())
			{
				++report.objectLinkErrors;
			}
			else
			{
				const BoundsTreeObject& object = m_objects[node.object];
				if (object.node != nodeIndex)
				{
					++report.objectLinkErrors;
				}

				if (_options.checkExactUnion
				&&  !boundsEqualWithTolerance(node.bounds, object.bounds, _options.tolerance))
				{
					++report.unionErrors;
				}
			}
		}
		else
		{
			if (node.left >= m_nodes.size()
			||  node.right >= m_nodes.size()
			||  node.left == node.right)
			{
				++report.childLinkErrors;
				continue;
			}

			const BoundsTreeNode& left = m_nodes[node.left];
			const BoundsTreeNode& right = m_nodes[node.right];

			if (left.parent != nodeIndex || right.parent != nodeIndex)
			{
				++report.childLinkErrors;
			}

			if (left.depth != node.depth + 1u || right.depth != node.depth + 1u)
			{
				++report.depthErrors;
			}

			if (!boundsContains(node.bounds, left.bounds, _options.tolerance))
			{
				++report.coverageErrors;
			}

			if (!boundsContains(node.bounds, right.bounds, _options.tolerance))
			{
				++report.coverageErrors;
			}

			if (_options.checkExactUnion)
			{
				const Bounds expected = boundsUnion(left.bounds, right.bounds);
				if (!boundsEqualWithTolerance(node.bounds, expected, _options.tolerance))
				{
					++report.unionErrors;
				}
			}
		}
	}

	for (uint32_t objectId = 0; objectId < m_objects.size(); ++objectId)
	{
		const BoundsTreeObject& object = m_objects[objectId];
		if (object.node >= m_nodes.size()
		||  m_nodes[object.node].object != objectId)
		{
			++report.objectLinkErrors;
		}
	}

	for (uint32_t nodeIndex = 0; nodeIndex < m_nodes.size(); ++nodeIndex)
	{
		if (!visited[nodeIndex])
		{
			++report.reachabilityErrors;
		}
	}

	return report;
}

BoundsTreeValidationReport BoundsTree::repair()
{
	if (!m_nodes.empty())
	{
		for (uint32_t nodeIndex : m_bottomUpOrder)
		{
			recomputeNode(nodeIndex);
		}

		for (BoundsTreeNode& node : m_nodes)
		{
			node.dirty = false;
		}

		clearDirtyQueues();
	}

	m_lastReport = validate(BoundsTreeValidationOptions{
		true,
		true,
		m_config.tolerance
	});
	return m_lastReport;
}

uint32_t BoundsTree::cullAabb(const Bounds& _query, uint32_t* _outIds, uint32_t _capacity) const
{
	if (m_nodes.empty() || _outIds == nullptr || _capacity == 0 || m_root >= m_nodes.size())
	{
		return 0;
	}

	std::vector<uint32_t> stack;
	stack.reserve(64);
	stack.push_back(m_root);

	uint32_t visibleCount = 0;
	while (!stack.empty())
	{
		const uint32_t nodeIndex = stack.back();
		stack.pop_back();

		const BoundsTreeNode& node = m_nodes[nodeIndex];
		if (!boundsIntersects(node.bounds, _query))
		{
			continue;
		}

		if (node.object != BGFX_BOUNDS_INVALID_INDEX)
		{
			if (visibleCount < _capacity)
			{
				_outIds[visibleCount] = node.object;
				++visibleCount;
			}
			continue;
		}

		if (node.right < m_nodes.size())
		{
			stack.push_back(node.right);
		}
		if (node.left < m_nodes.size())
		{
			stack.push_back(node.left);
		}
	}

	return visibleCount;
}

std::vector<uint32_t> BoundsTree::cullAabb(const Bounds& _query) const
{
	std::vector<uint32_t> ids(m_objects.size());
	const uint32_t count = cullAabb(_query, ids.data(), static_cast<uint32_t>(ids.size()));
	ids.resize(count);
	return ids;
}

uint32_t BoundsTree::cullFrustum(
	const BoundsPlane* _planes,
	uint32_t _planeCount,
	uint32_t* _outIds,
	uint32_t _capacity) const
{
	if (m_nodes.empty() || _planes == nullptr || _planeCount == 0
	||  _outIds == nullptr || _capacity == 0 || m_root >= m_nodes.size())
	{
		return 0;
	}

	std::vector<uint32_t> stack;
	stack.reserve(64);
	stack.push_back(m_root);

	uint32_t visibleCount = 0;
	while (!stack.empty())
	{
		const uint32_t nodeIndex = stack.back();
		stack.pop_back();

		const BoundsTreeNode& node = m_nodes[nodeIndex];
		if (!boundsIntersectsPlanes(node.bounds, _planes, _planeCount))
		{
			continue;
		}

		if (node.object != BGFX_BOUNDS_INVALID_INDEX)
		{
			if (visibleCount < _capacity)
			{
				_outIds[visibleCount] = node.object;
				++visibleCount;
			}
			continue;
		}

		if (node.right < m_nodes.size())
		{
			stack.push_back(node.right);
		}
		if (node.left < m_nodes.size())
		{
			stack.push_back(node.left);
		}
	}

	return visibleCount;
}

std::vector<uint32_t> BoundsTree::cullFrustum(const BoundsPlane* _planes, uint32_t _planeCount) const
{
	std::vector<uint32_t> ids(m_objects.size());
	const uint32_t count = cullFrustum(_planes, _planeCount, ids.data(), static_cast<uint32_t>(ids.size()));
	ids.resize(count);
	return ids;
}

} // namespace bgfx
