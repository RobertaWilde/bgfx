# Flip-free rotation interpolation for large instance batches

This directory contains the acceptance test and benchmark for the rotation
interpolation fix used by the mass-instance path in
[`examples/05-instancing/`](../../examples/05-instancing/instancing.cpp).

The reusable, dependency-free (C++17, header-only) implementation lives in
[`examples/common/instance_rotation.h`](../../examples/common/instance_rotation.h).
It is included directly by the instancing example and by this harness, so there
is a single source of truth.

## Problem

With tens of thousands of instances rotating over time, two classic defects
produce visible orientation flips or the wrong (long) interpolation arc at
certain angles:

- **Quaternion double cover:** `q` and `-q` encode the same rotation. When the
  endpoint quaternions are on opposite hemispheres (`dot(q0,q1) < 0`), a naive
  slerp traverses the long arc, and the `sin(omega)` denominator blows up near
  the singular angles (`omega -> 0` or `omega -> pi`), yielding jumps/NaN.
- **Wrapped Euler angles:** lerping angles that have been reduced to
  `[-pi, pi]` jumps by `2*pi` at the wrap seam, so the interpolation reverses
  direction or takes the long way around. Float precision also degrades when
  angles are accumulated without bound over long runs.

## Solution

`instance_rotation.h` provides:

- `wrapPi`, `wrapTwoPi`, `shortestDelta`, `advanceWrapped` — continuous angle
  unwrapping and bounded per-frame phases (root-cause fix for seam flips and
  long-run jitter).
- `lerpAngleShort` / `interpolateAngle` — shortest-arc scalar angle
  interpolation with the endpoint delta unwrapped before blending. This is the
  hot path wired into `05-instancing`: per-instance key deltas are
  pre-unwrapped into a key table, so each frame is a plain
  `angle0 + delta * u` followed by the same `mtxRotateXY` trig as the original
  code. Cost is effectively unchanged.
- `slerp` / `slerpMatrix` — robust constant-speed quaternion slerp with
  endpoint sign canonicalization (`dot < 0` flips `q1`), a stable
  `atan2(sqrt(1-d^2), dot)` formulation, and a normalized-lerp fallback at the
  near-identity singularity. Output is written as the exact column-major
  `float[16]` layout used by `bx::mtxFromQuaternion` and the instance shader.
- `nlerpMatrix` — branch/trig-free normalized shortest-arc interpolation for
  very large quaternion-keyed batches; it traces the same great-circle arc as
  slerp (only the speed profile differs).
- `mtxRotateXY` / `quatFromRotateXY` — bx-compatible matrix construction and a
  bridge quaternion verified to reproduce `bx::mtxRotateXY` to ~`6e-8`.
- `matrixGeodesicAngle` — convention-independent orientation distance used by
  the flip audit.

The instancing example gained a `Flip-free rotation interp` checkbox (on by
default). The new path uses a precomputed per-cell key table rebuilt when the
grid side changes and a seamless smooth-cycle parameter; unchecking restores the
original `bx::mtxRotateXY(time + offsets)` path for A/B comparison.

## Verify

```sh
tests/rotation/run.sh
```

The script compiles `rotation_acceptance.cpp` with the host compiler
(`-std=c++17 -O3 -Wall -Wextra -Wpedantic`; the sources also build clean under
the example's `-std=c++20 -Werror -Wshadow` flags) and runs one binary that
checks all three requirements. It exits `0` only on success.

What it checks:

1. **Continuity / zero flips** — ~28k endpoint-pair scans over structured
   multi-turn angle sweeps (`[-4pi, 4pi]`, exact `+/-pi`, `+/-2pi`, large
   angles), an Euler-XY wrap grid, 20k random quaternion pairs (both
   hemispheres), and near-singular / double-cover adversaries. For every pair it
   densely samples the interpolation and counts frame-to-sample orientation
   jumps above `0.25 rad`, wrong (long) arc traversal, and non-finite output.
   The new `slerp`, `nlerp`, and angle paths report **0 flips / 0 wrong paths /
   0 NaN** and match an independent double-precision reference to
   `~1.2e-6`. Explicit seam cases assert the midpoint is the geodesic midpoint.
   Deliberately buggy comparators are run alongside to prove the audit is
   sensitive: naive un-canonicalized slerp produces thousands of wrong paths and
   ~129k non-finite samples; a wrapped-Euler stream produces wrap-boundary
   jumps.
2. **Performance** — interleaved, median-of-51 per-frame timings for 100,000
   instances writing the same 80-byte (mat4 + RGBA) instance records as the
   example, comparing the current Euler loop against the shipped
   angle-unwrapped path (and the quaternion paths). Typical result on the
   reference machine (AMD Ryzen 7 9700X, g++ 15, shared host): shipped path
   **~1.00-1.03x** of the current loop (limit `1.10x`); `nlerp` ~`0.9-1.08x`;
   exact `slerp` is the general keyframe reference and is slower because it
   evaluates angle trig (it is not the shipped Euler-driven hot path).
3. **No jitter at 100k** — 100,000 instances x 600 frames through the production
   fused slerp path with diverse keyframes and a slow loop parameter repeatedly
   crossing every angle/hemisphere region: **0 jump events, 0 non-finite
   matrices, max frame-to-frame orientation step ~0.05 rad** (threshold
   `0.25 rad`). A separate 4000-frame continuous multi-wrap stream through the
   bounded-phase track also reports 0 flips (max step ~0.05 rad).

A separate development oracle cross-checks the header against the engine's own
`bx::slerp` / `bx::mtxFromQuaternion` / `bx::mtxRotateXY` over 200k random
cases (maximum orientation error `3e-7`, matrix element error `1.4e-6`).

The modified `examples/05-instancing` target also builds and links with the
repository's GENie/gmake Linux configuration (`config=debug64`,
`-std=c++20 -Werror`) and runs for multiple seconds on the Vulkan backend
without errors.
