#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

ARTIFACT_DIR="$ROOT/artifacts"
BIN_DIR="${RENDER_TARGET_POOL_BUILD_DIR:-/tmp/uid76671-render-target-pool}"
mkdir -p "$ARTIFACT_DIR" "$BIN_DIR"

CXX_BIN="${CXX:-g++}"
WARNING_FLAGS=(-Wall -Wextra -Wshadow)
INCLUDE_FLAGS=(-I"$ROOT/examples/common")
TEST_SOURCE="$ROOT/tests/render_target_pool/test_render_target_pool.cpp"
BENCH_SOURCE="$ROOT/tests/render_target_pool/benchmark_render_target_pool.cpp"
COMPONENT_SOURCE="$ROOT/examples/common/render_target_pool.cpp"

echo "[1/8] Whitespace and diff checks"
git diff --check
if grep -RInE '[[:blank:]]+$' \
	"$ROOT/examples/common/render_target_pool.h" \
	"$ROOT/examples/common/render_target_pool.cpp" \
	"$ROOT/examples/common/render_target_pool_bgfx.h" \
	"$ROOT/tests/render_target_pool" \
	"$ROOT/scripts/verify-render-target-pool.sh"; then
	echo "trailing whitespace found" >&2
	exit 1
fi

echo "[2/8] Strict C++17 functional, stress and concurrency run"
"$CXX_BIN" -std=c++17 -O2 "${WARNING_FLAGS[@]}" -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/render_target_pool_tests"
"$BIN_DIR/render_target_pool_tests" 2>&1 | tee "$ARTIFACT_DIR/render-target-pool-verify.txt"

echo "[3/8] C++20 strict compatibility quick run"
"$CXX_BIN" -std=c++20 -O2 "${WARNING_FLAGS[@]}" -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/render_target_pool_tests_cpp20"
"$BIN_DIR/render_target_pool_tests_cpp20" --quick \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-cpp20.txt"

echo "[4/8] AddressSanitizer + UndefinedBehaviorSanitizer full stress"
"$CXX_BIN" -std=c++17 -O1 -g -fsanitize=address,undefined \
	-fno-omit-frame-pointer "${WARNING_FLAGS[@]}" \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/render_target_pool_tests_asan"
"$BIN_DIR/render_target_pool_tests_asan" \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-asan-ubsan.txt"

echo "[5/8] ThreadSanitizer full concurrent stress"
"$CXX_BIN" -std=c++17 -O1 -g -fsanitize=thread \
	-fno-omit-frame-pointer "${WARNING_FLAGS[@]}" \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/render_target_pool_tests_tsan"
"$BIN_DIR/render_target_pool_tests_tsan" \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-tsan.txt"

echo "[6/8] Performance comparison against simple keyed pool"
"$CXX_BIN" -std=c++17 -O2 "${WARNING_FLAGS[@]}" -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$BENCH_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/render_target_pool_bench"
"$BIN_DIR/render_target_pool_bench" \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-bench.txt"

"$CXX_BIN" -std=c++17 -O3 -DNDEBUG "${WARNING_FLAGS[@]}" \
	"${INCLUDE_FLAGS[@]}" \
	"$BENCH_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/render_target_pool_bench_o3"
"$BIN_DIR/render_target_pool_bench_o3" \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-bench-release-o3.txt"

echo "[7/8] bgfx adapter header compile check"
cat > "$BIN_DIR/bgfx_adapter_check.cpp" <<'CPP'
#include "render_target_pool_bgfx.h"

int main()
{
	render_target_pool::bgfx_adapter::BgfxRenderTargetBackend backend;
	render_target_pool::PoolConfig config;
	render_target_pool::RenderTargetPool pool(backend, config);
	return pool.capacity() == render_target_pool::kDefaultMaxTargets ? 0 : 1;
}
CPP
"$CXX_BIN" -std=c++17 -Wall -Wextra -Wshadow -Werror -fsyntax-only \
	-I"$ROOT/examples/common" \
	-I"$ROOT/include" \
	-I"$ROOT/3rdparty/bx/include" \
	-I"$ROOT/3rdparty/bimg/include" \
	"$BIN_DIR/bgfx_adapter_check.cpp" \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-bgfx-adapter-check.txt"

echo "[8/8] CMake/CTest"
cmake -S "$ROOT/tests/render_target_pool" -B "$BIN_DIR/cmake" -DCMAKE_BUILD_TYPE=Release \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-cmake-configure.txt"
cmake --build "$BIN_DIR/cmake" -j"$(nproc)" \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-cmake-build.txt"
ctest --test-dir "$BIN_DIR/cmake" --output-on-failure \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-ctest.txt"

echo "VERIFY_RENDER_TARGET_POOL_OK"
