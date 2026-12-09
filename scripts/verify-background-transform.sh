#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

ARTIFACT_DIR="$ROOT/artifacts"
BIN_DIR="${BACKGROUND_TRANSFORM_BUILD_DIR:-/tmp/uid74599-background-transform}"
mkdir -p "$ARTIFACT_DIR" "$BIN_DIR"

CXX_BIN="${CXX:-g++}"
WARNING_FLAGS=(-Wall -Wextra -Wshadow)
INCLUDE_FLAGS=(-I"$ROOT/examples/common")
TEST_SOURCE="$ROOT/tests/background_transform/test_background_transform.cpp"
BENCH_SOURCE="$ROOT/tests/background_transform/benchmark_background_transform.cpp"
COMPONENT_SOURCE="$ROOT/examples/common/background_transform.cpp"

echo "[1/6] Whitespace and repository diff checks"
git diff --check
if grep -RInE '[[:blank:]]+$' \
	"$ROOT/examples/common/background_transform.h" \
	"$ROOT/examples/common/background_transform.cpp" \
	"$ROOT/tests/background_transform" \
	"$ROOT/scripts/verify-background-transform.sh"; then
	echo "trailing whitespace found" >&2
	exit 1
fi

echo "[2/6] Strict C++20 full functional, one-hour frame and measurement run"
"$CXX_BIN" -std=c++20 -O2 "${WARNING_FLAGS[@]}" -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/background_transform_tests"
"$BIN_DIR/background_transform_tests" 2>&1 | tee "$ARTIFACT_DIR/background-transform-verify.txt"

echo "[3/6] AddressSanitizer + UndefinedBehaviorSanitizer full one-hour-frame stress"
"$CXX_BIN" -std=c++17 -O1 -g -fsanitize=address,undefined \
	-fno-omit-frame-pointer "${WARNING_FLAGS[@]}" \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/background_transform_tests_asan"
"$BIN_DIR/background_transform_tests_asan" --skip-bench \
	2>&1 | tee "$ARTIFACT_DIR/background-transform-asan-ubsan.txt"

echo "[4/6] ThreadSanitizer full rotation and eight concurrent readers"
"$CXX_BIN" -std=c++17 -O1 -g -fsanitize=thread \
	-fno-omit-frame-pointer "${WARNING_FLAGS[@]}" \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/background_transform_tests_tsan"
"$BIN_DIR/background_transform_tests_tsan" --skip-bench \
	2>&1 | tee "$ARTIFACT_DIR/background-transform-tsan.txt"

echo "[5/6] Standalone performance measurement"
"$CXX_BIN" -std=c++20 -O2 "${WARNING_FLAGS[@]}" \
	"${INCLUDE_FLAGS[@]}" \
	"$BENCH_SOURCE" "$COMPONENT_SOURCE" -lpthread \
	-o "$BIN_DIR/background_transform_bench"
"$BIN_DIR/background_transform_bench" 2>&1 | tee "$ARTIFACT_DIR/background-transform-bench.txt"

echo "[6/6] bgfx example-36-sky integration build"
GENERATED_MAKE="$ROOT/.build/projects/gmake-linux-gcc/Makefile"
if [[ -f "$GENERATED_MAKE" ]]; then
	make -C "$ROOT/.build/projects/gmake-linux-gcc" example-36-sky config=release64 -j"$(nproc)" \
		2>&1 | tee "$ARTIFACT_DIR/background-transform-example-build.txt"
else
	echo "Generated bgfx Makefile not found; skipping full example build." \
		| tee "$ARTIFACT_DIR/background-transform-example-build.txt"
fi

echo "VERIFY_BACKGROUND_TRANSFORM_OK"
