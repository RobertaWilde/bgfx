# Depth Convention Checks

Standalone regression and performance checks for the bgfx backend/NDC
consistency table in `include/bgfx/depth_conventions.h` and
`src/depth_conventions.cpp`.

## Build and run

```sh
cd tests/depth_conventions
make test
make perf
```

`make test` covers the table and deterministic boundary cases. `make perf`
adds the required gate: 1,000 projection-matrix conversions must complete in
at most 5 ms on the current machine.

## Backend table

| Backend | NDC Z range | Y direction | Projection convention |
| --- | --- | --- | --- |
| `Noop` | `0..1` | top-to-bottom | identity/no-render contract |
| `AGC` (PS5) | `0..1` | top-to-bottom | native console projection |
| `Direct3D11` | `0..1` | top-to-bottom | D3D column-major projection |
| `Direct3D12` | `0..1` | top-to-bottom | D3D column-major projection |
| `GNM` (PS4) | `0..1` | top-to-bottom | native console projection |
| `Metal` | `0..1` | top-to-bottom | Metal column-major projection |
| `NVN` (Switch) | `0..1` | top-to-bottom | native console projection |
| `OpenGLES` | `-1..1` | bottom-to-top | OpenGL-style column-major projection |
| `OpenGL` | `-1..1` | bottom-to-top | OpenGL-style column-major projection |
| `Vulkan` | `0..1` | top-to-bottom | Vulkan projection with flipped viewport Y |
| `WebGPU` | `0..1` | top-to-bottom | WebGPU clip projection |

The compile-time table is `bgfx::depth_conventions::kBackendConventionTable`.
`validateCapsConvention()` compares `Caps::homogeneousDepth` and
`Caps::originBottomLeft` with the selected row during initialization and
backend transitions. `ConventionSubmissionGuard` pins the table generation for
a projection batch and rejects a commit if the backend changes while the batch
is open.

## Covered boundaries

- Z ranges `0..1` and `-1..1`, including near/far NDC endpoints.
- Y direction flip between bottom-to-top and top-to-bottom.
- Perspective and orthographic projection matrix conversion and round trips.
- Runtime detection of Z/Y cap/table mismatches and unknown backends.
- Backend switch between `beginSubmission()` and `commitSubmission()`.
- A new submission after the switch uses the new backend convention.
- 1,000 conversions measured with `std::chrono` and enforced at 5 ms.
