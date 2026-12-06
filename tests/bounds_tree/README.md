# Bounds Tree Checks

Standalone regression and benchmark for `bgfx::BoundsTree` in
`include/bgfx/bounds_tree.h` and `src/bounds_tree.cpp`.

## Build and run

```sh
cd tests/bounds_tree
make test
make perf
```

`make test` runs deterministic edge-case and culling-consistency checks.
`make perf` also runs a 100,000-object benchmark with the built-in affected
coverage check enabled and fails if the measured all-motion `update()` or
submit-plus-update median exceeds 2 ms on the current machine. The separate
`full validate()` measurement covers the slower O(n) structural audit used for
debugging or periodic consistency sweeps.

The benchmark alternates between two complete 100,000-object frames. The
all-object case uses the contiguous post-order refit fast path; the sparse
case updates 100 objects and exercises depth-bucket dirty propagation.

## Covered cases

- Cross-subtree movement: objects move between opposite spatial clusters and
  randomized regions; tree culling results are compared with a linear scan.
- Degenerate bounds: zero-size/point AABBs, duplicate coordinates, inverted
  boxes, NaN, and infinities.
- Lost dirty marks: dirty flags are cleared while the depth work list remains;
  stale ancestor bounds are recovered by `BoundsTree::repair()`.
- Depth limit: `maxDepth = 0/1` boundary cases and rejected oversized builds;
  corrupted depth fields are reported by `validate()`.
- Structural consistency: parent/child back-pointers, reachability, depth,
  leaf/object mapping, exact union, and parent-to-child coverage.
- Culling consistency: AABB and six-plane frustum traversal against brute-force
  object tests.
