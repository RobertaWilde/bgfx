# Depth Prepass Benefit Gate

Standalone regression and performance checks for
`include/bgfx/depth_prepass.h` and `src/depth_prepass.cpp`.

The controller makes one decision per frame from aggregate overdraw data. It
does not walk draw calls, so its cost is independent of scene complexity.

## Build and run

```sh
cd tests/depth_prepass
make test      # Deterministic boundary checks.
make perf      # Correctness plus the 0.1 ms per-frame gate.
make check     # Same as `make test && make perf`.
make clean
```

The test binary is self-contained and links the production
`src/depth_prepass.cpp`; it does not need a GPU or the full bgfx dependency
tree.

## Decision model

Each `Record` keeps the required columns:

| Column | Meaning |
| --- | --- |
| `frameNum` | bgfx frame number. |
| `overdrawRate` | `totalFragments / viewportPixels`. |
| `opaqueOverdrawRate` | `opaqueFragments / viewportPixels`; only opaque fragments can be culled by a prepass. |
| `prepassCostNs` | Rasterization, geometry, command and depth-write/clear bandwidth cost. |
| `benefitNs` | Shading and color-bandwidth work avoided by hidden opaque fragments. |
| `netBenefitNs` / `benefitCostRatio` | Decision basis. |
| `compatibility` / `reason` | Why the decision was accepted, held or rejected. |

Bandwidth uses the identity `1 GB/s == 1 byte/ns`. The prepass cost includes
the optional depth clear, the depth writes for visible opaque pixels, prepass
triangles, and opaque draw submissions. The benefit includes hidden opaque
fragments and the configured main-pass bytes/shading cost per fragment.

## Dynamic switch

`Mode::Auto` uses two thresholds plus a consecutive-frame debounce:

- Enable only when the ratio is at least `enableRatio` and net benefit meets
  `minimumNetBenefitNs`.
- Disable only when the ratio is at most `disableRatio` or net benefit falls
  below the minimum.
- Values inside the dead band hold the current state.
- A candidate must persist for `switchFrames` frames before toggling.

`Mode::Enabled` and `Mode::Disabled` override the ratio thresholds. Neither
can override a prepass/main-pass incompatibility.

## Covered boundaries

- Zero overdraw: a prepass cannot remove any opaque fragments; the decision is
  off with `NoOverdraw`.
- Fully transparent scene: zero opaque fragments make a depth prepass useless
  even when the total overdraw rate is high; the decision is off with
  `AllTransparent`.
- Prepass/main-pass inconsistency: depth function, depth format, sample count,
  depth target, depth range, color writes and depth test/write state are
  compared. Any mismatch disables the prepass immediately, even in forced mode.
- Switch jitter: alternating favorable/unfavorable frames reset the debounce,
  so the state does not toggle until the candidate is stable.
- Invalid input: zero viewport and non-finite/negative costs produce an off
  decision instead of NaN propagation.
- History: the controller keeps a bounded 64-frame ring of records.
- Performance: 10,000 decisions are measured and the gate fails above
  0.1 ms per frame. On the reference Linux container it is about 0.00002 ms.

## bgfx integration

`bgfx_p.h` owns one controller per context. `bgfx.cpp` makes the decision at
the frame boundary. Feed aggregate measurements before `bgfx::frame()`:

```cpp
using namespace bgfx::depth_prepass;

FrameInput input{};
input.viewportPixels = width * height;
input.totalFragments = measuredTotalFragments;
input.opaqueFragments = measuredOpaqueFragments;
input.transparentFragments = measuredTransparentFragments;
input.opaqueCoveredPixels = measuredVisibleOpaquePixels;
input.prepassTriangles = opaqueTriangles;
input.opaqueDraws = opaqueDraws;
input.bandwidthGBps = 100.0f;
input.prepass = passStateFromBgfxState(BGFX_STATE_DEFAULT, true);
input.main = passStateFromBgfxState(
    BGFX_STATE_WRITE_RGB
    | BGFX_STATE_WRITE_A
    | BGFX_STATE_WRITE_Z
    | BGFX_STATE_DEPTH_TEST_LEQUAL
    );
setFrameInput(input);

bgfx::frame();

const Record* record = getFrameRecord();
bool runPrepass = record->prepassEnabled;
```

`formatRecord()` renders the full decision basis, for example:

```
frame=43 overdraw=4.000 opaque=4.000 hidden=3.000
bytes=8000000 savedBytes=12000000 prepassCost=80000ns benefit=120000ns net=40000ns ratio=1.500
enabled=1 candidate=1 pending=0 compatibility=Compatible reason=AutoEnabled
```

The controller decides whether the application should run the depth-only
pass. The application still owns the depth-only program and submissions, which
is required because bgfx cannot infer a depth-only fragment program from an
arbitrary main-pass program.
