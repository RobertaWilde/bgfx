# Bloom Threshold, Downsample, and Energy Checks

Deterministic regression and a 4K planning benchmark for the public bloom
planner in `include/bgfx/bloom.h` and `src/bloom.cpp`.

## Build and run

```sh
cd tests/bloom
make test
make perf
make check
```

The test binary does not require a GPU or the full bgfx dependency tree. The
interactive `examples/38-bloom` example is the hardware path: it enables
`BGFX_DEBUG_PROFILER` and reports the summed GPU time of its bloom views.

## Level table

Every plan contains the required table columns:

| Column | Meaning |
| --- | --- |
| `level` | Chain index. Level 0 is the half-resolution bright-pass extraction. |
| `width`, `height` | Level render-target resolution. |
| `downsampleFactor` | Source-to-level reduction, `2^(level+1)`. |
| `weight` | Configured level weight. |
| `normalizedWeight` | `weight / sum(weights)`, computed before compositing. |
| `energyContribution` | Expected normalized fraction of extracted bloom energy. |

For 4K (`3840x2160`) with the default five levels, the rows are:

| Level | Resolution | Downsample | Weight | Normalized | Energy |
| --- | --- | --- | --- | --- | --- |
| 0 | `1920x1080` | 2x | 1.00 | 0.3333 | 0.3333 |
| 1 | `960x540` | 4x | 0.75 | 0.2500 | 0.2500 |
| 2 | `480x270` | 8x | 0.55 | 0.1833 | 0.1833 |
| 3 | `240x135` | 16x | 0.40 | 0.1333 | 0.1333 |
| 4 | `120x68` | 32x | 0.30 | 0.1000 | 0.1000 |

`createPlan()` normalizes the weights and fills both normalized columns before
any shader sees them. `validatePlan()` verifies that normalized weights and
energy contributions each sum to one within `kDefaultEnergyTolerance`.

## Covered boundaries

- All-black frame: zero extraction, zero expected/composite energy, no NaN.
- Single-point highlight: point energy divided by full-resolution pixel count
  is preserved through the equal-mean downsample model.
- `levelCount == 1`: one half-resolution level, normalized weight and energy
  contribution are exactly one when the configured weight is non-zero.
- All-zero weights: the plan is valid and disabled; normalization returns zero
  for every level, with no division by zero and zero composite energy.
- Threshold/knee behavior: pixels below the threshold are removed, values in
  the knee fade smoothly, and raising the threshold changes the result.
- Invalid size, level count, threshold, knee, intensity, weights, and non-finite
  values are rejected by status flags.
- An intentionally mismatched level energy is reported as `EnergyMismatch`.

## Performance gate

`make perf` builds and validates 1,000 4K plans. Each iteration must stay under
the `bgfx::bloom::kFrameBudgetMs` gate of 2 ms. The actual 4K GPU gate is shown
in `examples/38-bloom`: the profiler sums every bloom view's GPU time and
compares it with 2 ms.
