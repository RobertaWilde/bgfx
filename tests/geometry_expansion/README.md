# Geometry Expansion Guard Checks

Standalone regression and benchmark for bgfx's geometry-shader expansion
budget table in `include/bgfx/geometry_expansion.h` and
`src/geometry_expansion.cpp`.

The table keeps the required columns:

| Column | Meaning |
| --- | --- |
| `shaderKey` / `shaderName` | Geometry shader/program identity. |
| `inputPrimitive` | bgfx topology supplied to the geometry expansion. |
| `maxOutput` | Compile-time declared/platform-clamped maximum output primitives per GS invocation. |
| `actualOutput` | Latest runtime actual or conservative planned output per GS invocation. |

Each row also stores the target platform profile, amplified total after input
primitive count, draw instances, and validation counters.

## Build and run

```sh
cd tests/geometry_expansion
make test      # Build and run all deterministic boundary checks.
make perf      # Run correctness plus the 1000-shader / 50 ms gate.
make check     # Same as `make test && make perf`.
make clean
```

The test binary is self-contained and does not require a GPU or the full bgfx
dependency tree. It compiles the production `src/geometry_expansion.cpp` with
the repository's public include path.

## Covered acceptance cases

- Output zero: a GS invocation may emit zero primitives; runtime validation
  accepts `actualOutput == 0` and reports zero amplified output.
- Exact upper bound: `actualOutput == maxOutput` and
  `requestedMaxOutput == platformPrimitiveLimit` are accepted inclusively;
  one greater is rejected.
- Platform variation: Direct3D 11 uses a 1024-vertex point budget, Vulkan and
  OpenGL ES use the conservative 256-vertex baseline, while Metal and WebGPU
  report no classic geometry-stage support and require the non-geometry
  fallback.
- Instancing amplification:
  `outputPerInvocation * inputPrimitives * instances` is checked with
  overflow-safe arithmetic. A 256-output Vulkan row with 1024 input
  primitives and four instances reaches exactly 1,048,576 and passes; five
  instances exceeds the aggregate guard and produces a `ReduceInstances`
  plan with `safeInstances == 4`.
- Split-draw degradation: a large input range produces a
  `SplitDraw` plan; the test replays the batches and verifies every batch is
  accepted and the batch count is correct.
- Overflow: maximum `uint32_t` factors are rejected as `Overflow` instead of
  wrapping.
- Compile degradation: an over-platform descriptor can be registered as a
  clamped degraded row (for example 512 requested on Vulkan becomes 256).
- Manifest parsing: the compact `BGFX_GEOMETRY_EXPANSION` source marker is
  parsed and validated.
- Performance: 1000 table rows are batch-validated 20 times. The gate fails
  if the worst observed `validateTable()` call reaches 50 ms. On the reference
  Linux container the measured worst case is a few microseconds.

## Integration points

- Register a compiled geometry descriptor with the same key used by the
  `ProgramHandle` submitted to bgfx:

```cpp
using namespace bgfx::geometry;
CompileRequest request{};
request.shaderKey = program.idx;
request.platform = bgfx::getRendererType();
request.inputPrimitive = bgfx::Topology::TriList;
request.outputPrimitive = OutputTopology::PointList;
request.declaredMaxOutputVertices = 256;
request.maxOutputPrimitives = 256;

CompileResult compiled = expansionTable().registerCompile(request);
if (Status::Ok != compiled.status && Status::Degraded != compiled.status)
{
    // Reject the shader/program or select compiled.fallback/degradation plan.
}

// The normal bgfx::Encoder::submit() path validates registered rows using
// the draw topology, primitive count, and instance count.
```

- `src/bgfx_p.h` includes the public guard header.
- `src/bgfx.cpp` `EncoderImpl::submit()` performs a runtime table lookup for
  registered geometry programs, computes the input primitive count from the
  active topology/index/vertex count and instance count, validates the
  conservative maximum expansion, and drops an over-budget draw with a warning.
  Existing programs without a geometry table row take the no-row fast path.
- `src/amalgamated.cpp` includes the implementation for amalgamated builds;
  `scripts/bgfx.lua` excludes the standalone translation unit in that mode to
  avoid duplicate symbols.
