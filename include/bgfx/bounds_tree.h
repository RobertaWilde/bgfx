#ifndef BGFX_BOUNDS_TREE_H_HEADER_GUARD
#define BGFX_BOUNDS_TREE_H_HEADER_GUARD

#include <cmath>
#include <cstdint>
#include <vector>

namespace bgfx
{

constexpr uint32_t BGFX_BOUNDS_INVALID_INDEX = UINT32_MAX;
constexpr uint32_t BGFX_BOUNDS_DEFAULT_MAX_DEPTH = 64;
constexpr uint32_t BGFX_BOUNDS_MAX_CONFIG_DEPTH = 4096;

/// Axis-aligned bounding box. Coordinates are stored as min/max corners.
struct Bounds
{
	float min[3];
	float max[3];

	Bounds()
		: min{ 0.0f, 0.0f, 0.0f }
		, max{ 0.0f, 0.0f, 0.0f }
	{
	}

	Bounds(float _minX, float _minY, float _minZ, float _maxX, float _maxY, float _maxZ)
		: min{ _minX, _minY, _minZ }
		, max{ _maxX, _maxY, _maxZ }
	{
	}

	static Bounds point(float _x, float _y, float _z)
	{
		return Bounds(_x, _y, _z, _x, _y, _z);
	}

	static Bounds fromCenterExtents(float _cx, float _cy, float _cz, float _hx, float _hy, float _hz)
	{
		return Bounds(
			_cx - _hx, _cy - _hy, _cz - _hz,
			_cx + _hx, _cy + _hy, _cz + _hz
			);
	}

	bool isValid() const
	{
		for (uint32_t axis = 0; axis < 3; ++axis)
		{
			if (!std::isfinite(min[axis])
			||  !std::isfinite(max[axis])
			||  min[axis] > max[axis])
			{
				return false;
			}
		}

		return true;
	}

	bool isDegenerate() const
	{
		return min[0] == max[0]
		    || min[1] == max[1]
		    || min[2] == max[2];
	}

	bool isPoint() const
	{
		return min[0] == max[0]
		    && min[1] == max[1]
		    && min[2] == max[2];
	}

	bool operator==(const Bounds& _other) const
	{
		return min[0] == _other.min[0]
		    && min[1] == _other.min[1]
		    && min[2] == _other.min[2]
		    && max[0] == _other.max[0]
		    && max[1] == _other.max[1]
		    && max[2] == _other.max[2];
	}

	bool operator!=(const Bounds& _other) const
	{
		return !(*this == _other);
	}
};

inline Bounds boundsUnion(const Bounds& _a, const Bounds& _b)
{
	return Bounds(
		std::min(_a.min[0], _b.min[0]),
		std::min(_a.min[1], _b.min[1]),
		std::min(_a.min[2], _b.min[2]),
		std::max(_a.max[0], _b.max[0]),
		std::max(_a.max[1], _b.max[1]),
		std::max(_a.max[2], _b.max[2])
		);
}

/// Returns true when `_child` is fully covered by `_parent`.
/// `_tolerance` is a relative tolerance scaled by coordinate magnitude.
inline bool boundsContains(const Bounds& _parent, const Bounds& _child, float _tolerance = 0.0f)
{
	if (_tolerance == 0.0f)
	{
		for (uint32_t axis = 0; axis < 3; ++axis)
		{
			if (_child.min[axis] < _parent.min[axis]
			||  _child.max[axis] > _parent.max[axis])
			{
				return false;
			}
		}

		return true;
	}

	for (uint32_t axis = 0; axis < 3; ++axis)
	{
		const float scale = std::max(
			1.0f,
			std::max(std::fabs(_parent.min[axis]), std::fabs(_parent.max[axis]))
			);
		const float epsilon = _tolerance * scale;

		if (_child.min[axis] + epsilon < _parent.min[axis]
		||  _child.max[axis] - epsilon > _parent.max[axis])
		{
			return false;
		}
	}

	return true;
}

inline bool boundsIntersects(const Bounds& _a, const Bounds& _b)
{
	for (uint32_t axis = 0; axis < 3; ++axis)
	{
		if (_a.max[axis] < _b.min[axis]
		||  _a.min[axis] > _b.max[axis])
		{
			return false;
		}
	}

	return true;
}

/// Plane equation is `normal · point + distance >= 0` for the visible/inside half-space.
struct BoundsPlane
{
	float nx;
	float ny;
	float nz;
	float distance;
};

/// Conservative AABB/frustum test. The box is rejected only when its most
/// favorable vertex for a plane is still outside that plane.
inline bool boundsIntersectsPlanes(const Bounds& _bounds, const BoundsPlane* _planes, uint32_t _planeCount)
{
	for (uint32_t planeIndex = 0; planeIndex < _planeCount; ++planeIndex)
	{
		const BoundsPlane& plane = _planes[planeIndex];
		float support = plane.distance;
		support += plane.nx >= 0.0f ? plane.nx * _bounds.max[0] : plane.nx * _bounds.min[0];
		support += plane.ny >= 0.0f ? plane.ny * _bounds.max[1] : plane.ny * _bounds.min[1];
		support += plane.nz >= 0.0f ? plane.nz * _bounds.max[2] : plane.nz * _bounds.min[2];

		if (support < 0.0f)
		{
			return false;
		}
	}

	return true;
}

enum class BoundsTreeStatus : uint8_t
{
	Ok = 0,
	NoObjects,
	InvalidConfig,
	InvalidBounds,
	InvalidObject,
	DepthLimitExceeded,
	TreeCorrupt,
	ValidationFailed
};

const char* boundsTreeStatusName(BoundsTreeStatus _status);

struct BoundsTreeConfig
{
	uint32_t maxDepth = BGFX_BOUNDS_DEFAULT_MAX_DEPTH;
	float tolerance = 1.0e-6f;
	/// Runs a cheap exact coverage check over nodes touched by the update.
	/// Full structural, link, depth, and union validation is available via
	/// validate() or updateAndValidate().
	bool validateAfterUpdate = true;
};

/// One hierarchical node. Every node owns a bounds, a dirty mark, and a parent
/// back-pointer. Leaves reference one object; internal nodes reference children.
struct BoundsTreeNode
{
	Bounds bounds;
	uint32_t parent = BGFX_BOUNDS_INVALID_INDEX;
	uint32_t left = BGFX_BOUNDS_INVALID_INDEX;
	uint32_t right = BGFX_BOUNDS_INVALID_INDEX;
	uint32_t object = BGFX_BOUNDS_INVALID_INDEX;
	uint32_t depth = 0;
	bool dirty = false;
};

struct BoundsTreeObject
{
	Bounds bounds;
	uint32_t node = BGFX_BOUNDS_INVALID_INDEX;
};

struct BoundsTreeValidationOptions
{
	bool checkExactUnion = true;
	bool requireClean = false;
	float tolerance = 1.0e-6f;
};

struct BoundsTreeValidationReport
{
	uint32_t nodeCount = 0;
	uint32_t objectCount = 0;
	uint32_t rootCount = 0;
	uint32_t reachableNodeCount = 0;
	uint32_t maxDepth = 0;
	uint32_t dirtyNodeCount = 0;
	uint32_t dirtyErrors = 0;
	uint32_t parentLinkErrors = 0;
	uint32_t childLinkErrors = 0;
	uint32_t depthErrors = 0;
	uint32_t invalidBoundsErrors = 0;
	uint32_t coverageErrors = 0;
	uint32_t unionErrors = 0;
	uint32_t objectLinkErrors = 0;
	uint32_t reachabilityErrors = 0;

	bool ok() const
	{
		return dirtyErrors == 0
		    && parentLinkErrors == 0
		    && childLinkErrors == 0
		    && depthErrors == 0
		    && invalidBoundsErrors == 0
		    && coverageErrors == 0
		    && unionErrors == 0
		    && objectLinkErrors == 0
		    && reachabilityErrors == 0;
	}
};

struct BoundsTreeStats
{
	uint64_t objectUpdates = 0;
	uint64_t batchUpdates = 0;
	uint64_t invalidUpdates = 0;
	uint64_t dirtyMarks = 0;
	uint64_t processedNodes = 0;
	uint64_t propagationSteps = 0;
};

/// Balanced binary AABB tree with incremental dirty-subtree refits.
///
/// The initial tree is built with median splits along the largest axis. Object
/// updates replace only the leaf bounds and mark that leaf dirty. `update()`
/// propagates dirty state by depth and recomputes only affected ancestor nodes.
/// Parent bounds are always exact unions of their children after `update()`.
class BoundsTree
{
public:
	BoundsTree();
	explicit BoundsTree(const BoundsTreeConfig& _config);

	BoundsTreeStatus build(const Bounds* _bounds, uint32_t _count);
	BoundsTreeStatus build(const std::vector<Bounds>& _bounds);

	/// Updates one object. Invalid or non-finite bounds are rejected and the
	/// previous valid bounds remain active.
	BoundsTreeStatus updateObject(uint32_t _objectId, const Bounds& _bounds);

	/// Batch update. When `_ids` is null, IDs are `[0, _count)`.
	BoundsTreeStatus updateObjects(const Bounds* _bounds, uint32_t _count, const uint32_t* _ids = nullptr);

	/// Marks an arbitrary node for recomputation. Useful for external tree repairs.
	BoundsTreeStatus markDirty(uint32_t _nodeIndex);

	/// Processes the dirty frontier bottom-up and optionally validates the tree.
	BoundsTreeStatus update();

	/// Processes dirty nodes and then runs the full consistency validator.
	BoundsTreeStatus updateAndValidate(BoundsTreeValidationReport* _report = nullptr);

	BoundsTreeValidationReport validate(const BoundsTreeValidationOptions& _options = BoundsTreeValidationOptions()) const;

	/// Full bottom-up refit and dirty-queue recovery. Used after lost dirty marks
	/// or external corruption of node bounds.
	BoundsTreeValidationReport repair();

	std::vector<uint32_t> cullAabb(const Bounds& _query) const;
	uint32_t cullAabb(const Bounds& _query, uint32_t* _outIds, uint32_t _capacity) const;

	std::vector<uint32_t> cullFrustum(const BoundsPlane* _planes, uint32_t _planeCount = 6) const;
	uint32_t cullFrustum(const BoundsPlane* _planes, uint32_t _planeCount, uint32_t* _outIds, uint32_t _capacity) const;

	uint32_t objectCount() const { return static_cast<uint32_t>(m_objects.size()); }
	uint32_t nodeCount() const { return static_cast<uint32_t>(m_nodes.size()); }
	uint32_t root() const { return m_root; }
	uint32_t maxDepthObserved() const { return m_maxDepth; }
	const BoundsTreeConfig& config() const { return m_config; }
	const BoundsTreeValidationReport& lastValidation() const { return m_lastReport; }
	const BoundsTreeStats& stats() const { return m_stats; }
	void resetStats() { m_stats = BoundsTreeStats(); }

	const BoundsTreeNode& node(uint32_t _index) const { return m_nodes[_index]; }
	BoundsTreeNode& node(uint32_t _index) { return m_nodes[_index]; }
	const BoundsTreeObject& object(uint32_t _index) const { return m_objects[_index]; }
	BoundsTreeObject& object(uint32_t _index) { return m_objects[_index]; }

	const std::vector<BoundsTreeNode>& nodes() const { return m_nodes; }
	std::vector<BoundsTreeNode>& nodes() { return m_nodes; }
	const std::vector<BoundsTreeObject>& objects() const { return m_objects; }
	std::vector<BoundsTreeObject>& objects() { return m_objects; }

private:
	void clearDirtyQueues();
	void queueNode(uint32_t _index);
	void recomputeNode(uint32_t _index);
	BoundsTreeValidationReport checkAffectedCoverage(const uint32_t* _indices, uint32_t _count) const;

	BoundsTreeConfig m_config;
	std::vector<BoundsTreeObject> m_objects;
	std::vector<BoundsTreeNode> m_nodes;
	std::vector<uint32_t> m_bottomUpOrder;
	std::vector<std::vector<uint32_t>> m_dirtyByDepth;
	std::vector<uint32_t> m_affectedScratch;
	mutable std::vector<uint8_t> m_validationVisited;
	mutable std::vector<uint32_t> m_validationStack;
	BoundsTreeValidationReport m_lastReport;
	BoundsTreeStats m_stats;
	uint32_t m_root = BGFX_BOUNDS_INVALID_INDEX;
	uint32_t m_maxDepth = 0;
	uint32_t m_dirtyCount = 0;
	uint32_t m_dirtyLeafCount = 0;
	bool m_fullRefitPending = false;
};

} // namespace bgfx

#endif // BGFX_BOUNDS_TREE_H_HEADER_GUARD
