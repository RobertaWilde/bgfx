# Instance Data Cache Checks

Standalone regression and benchmark for `bgfx::InstanceDataCache` in
`include/bgfx/instance_data_cache.h` and `src/instance_data_cache.cpp`.

## Build and run

```sh
cd tests/instance_data_cache
make test
make perf
```

`make test` runs deterministic lifecycle and randomized differential checks.
`make perf` additionally runs a 100,000-instance frame and fails when the
median update-plus-commit time exceeds 1 ms on the current machine.

## Covered cases

- Stable ID order: random insertion order is always exposed as ascending IDs,
  and packed data follows the same order.
- Incremental updates: only dirty IDs are copied by `commit()`; an unchanged
  commit produces no upload ranges.
- Instance removal: first, middle, last, missing, and dirty-before-commit
  removals preserve the remaining order and payloads.
- Instance addition: insertion at every sorted position preserves existing
  stable slots and produces correct packed rows.
- Slot reuse: removed slots are reused LIFO, get a newer version, and do not
  disturb unrelated instance slots.
- Data size changes: per-instance payload size changes, automatic 16-byte
  stride growth, explicit stride changes, trailing-zero fill, and rejected
  shrink below a live payload size.
- Randomized differential: add/update/remove operations are compared against
  a `std::map` reference after repeated commits.
- Sparse IDs: a large-ID range falls back from the direct slot array to the
  open-addressed table without changing sorted table semantics.
- Performance: 100,000 existing instances are updated and committed every
  frame through the batch update API without rebuilding or re-sorting the ID
  table.
