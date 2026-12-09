# Background Transform Component

`examples/common/background_transform.h` and
`examples/common/background_transform.cpp` provide a render-pipeline-facing
C++20 component for a distant sky/background pass.

The component derives a bx/bgfx-compatible 4x4 background view matrix from the
current camera quaternion on every frame. It never integrates orientation
incrementally, so a long rotation cannot accumulate state error. Invalid
quaternions, scales, FOV/aspect values and near/far planes are sanitized; the
last valid orientation is retained when a quaternion is invalid. Diagnostics
and a bounded direct-mapped transform cache are protected by an internal mutex.

## Direct call

```cpp
#include "background_transform.h"

background_transform::BackgroundTransformComponent background;

background_transform::BackgroundTransformComponent::Input input{};
input.cameraId = camera_id;
input.quaternion[0] = qx;
input.quaternion[1] = qy;
input.quaternion[2] = qz;
input.quaternion[3] = qw;
input.fovYDegrees = 60.0f;
input.aspect = float(width) / float(height);
input.homogeneousDepth = bgfx::getCaps()->homogeneousDepth ? 1 : 0;

background_transform::BackgroundTransformComponent::Output output{};
background.update(input, output);

bgfx::setViewRect(backgroundView, 0, 0, width, height);
bgfx::setViewTransform(backgroundView, output.matrix, output.projection);
```

The matrix uses the same storage and quaternion formula as
`bx::mtxFromQuaternion()` and the rotation part of `bx::mtxLookAt()`. The
`36-sky` example now obtains the matching quaternion through
`cameraGetOrientationQuaternion()` and submits the sky pass on view id `1` with
the component output. The landscape remains on view `0` with the full camera
transform.

## Tests

The zero-dependency test executable covers:

- stationary bit-stable output and cache hits;
- slow and fast yaw sequences, including 216,000 frames (one hour at 60 Hz);
- NaN/Inf/zero quaternions and scales;
- zero/negative/NaN/Inf FOV and aspect;
- invalid near/far planes;
- camera-id switching and malformed cameras;
- camera quaternion versus `bx::mtxLookAt` rotation convention;
- a hard cache bound after 100,000 unique inputs;
- eight concurrent reader threads during the full rotation sequence.

Run the repository verification script:

```bash
./scripts/verify-background-transform.sh
```

Or use the standalone CMake project:

```bash
cmake -S tests/background_transform -B build/background-transform
cmake --build build/background-transform -j
ctest --test-dir build/background-transform --output-on-failure
```

The benchmark executable reports median nanoseconds per call and frame budget
share. The functional test binary also supports `--quick` and
`--skip-bench`.
