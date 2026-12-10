# Vertex Buffer Alignment Checks

Standalone regression, concurrency, allocation, and overhead checks for
`bgfx::VertexBufferAlignmentValidator` in
`include/bgfx/vertex_buffer_alignment.h`.

## Build and run

```sh
cd tests/vertex_buffer_alignment
make test    # directed + randomized + concurrent checks
make perf    # validator versus equivalent range check, fails above 1.05x
make asan    # AddressSanitizer + UndefinedBehaviorSanitizer
make tsan    # ThreadSanitizer concurrent update/validate run
```

CMake/CTest is also supported:

```sh
cmake -S tests/vertex_buffer_alignment -B /tmp/vba -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/vba -j
ctest --test-dir /tmp/vba --output-on-failure
```

## Covered cases

- Common strides and padded buffer sizes, including non-16-byte strides.
- Unaligned base offsets and unaligned first vertices.
- Near-`UINT32_MAX` buffer sizes and 32-bit counts without wraparound.
- Multi-stream interleaving in one buffer, including per-attribute validation.
- Mismatched stream counts, duplicate stream IDs, and too many streams.
- Malformed descriptors: zero/huge stride, non-power-of-two alignment, null
  stream arrays, oversized counts, and out-of-range bases.
- Concurrent descriptor replacement while readers validate. The internal
  mutex protects the descriptor table; validation reads only a fixed-size
  snapshot of descriptors.
- No heap allocation during steady-state validation. Vertex contents are never
  copied: the descriptor has no data pointer.
- Temporary storage is bounded by
  `VertexBufferAlignmentValidator::kMaxTemporaryBytes` (at most 16 descriptors).

## Renderer integration

```cpp
bgfx::VertexBufferStream stream;
stream.bufferSize  = bufferSize;
stream.offset      = byteOffset;
stream.stride      = stride;
stream.startVertex = startVertex;
stream.numVertices = numVertices;
stream.alignment   = 4;

bgfx::VertexBufferValidationResult result = bgfx::validateVertexBuffer(stream);
if (!result)
{
	// Reject the draw and report result.status / result.error().
}
```

For descriptors updated by another thread, keep a
`bgfx::VertexBufferAlignmentValidator`, call `updateStream()` from the updater,
and call `validate()` immediately before submission.
