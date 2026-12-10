#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

ARTIFACT_DIR="$ROOT/artifacts/resource-preparation"
BUILD_DIR="${RESOURCE_PREPARATION_BUILD_DIR:-/tmp/uid80370-resource-preparation}"
CXX_BIN="${CXX:-g++}"
WARNING_FLAGS=(-Wall -Wextra -Wshadow)
INCLUDE_FLAGS=(-I"$ROOT/examples/common" -I"$ROOT/tests/resource_preparation")
COMPONENT="$ROOT/examples/common/resource_preparation.cpp"
TEST_SOURCE="$ROOT/tests/resource_preparation/test_resource_preparation.cpp"
BENCH_SOURCE="$ROOT/tests/resource_preparation/benchmark_resource_preparation.cpp"
RACE_SOURCE="$ROOT/tests/resource_preparation/race_repro.cpp"

mkdir -p "$ARTIFACT_DIR" "$BUILD_DIR"

echo "[1/10] Repository whitespace and source hygiene"
git diff --check
if grep -RInE '[[:blank:]]+$' \
	"$ROOT/examples/common/resource_preparation.h" \
	"$ROOT/examples/common/resource_preparation.cpp" \
	"$ROOT/tests/resource_preparation" \
	"$ROOT/scripts/verify-resource-preparation.sh"; then
	echo "trailing whitespace found" >&2
	exit 1
fi

echo "[2/10] Strict C++17 full functional, cancellation, release and 100k/64-thread stress"
"$CXX_BIN" -std=c++17 -O2 "${WARNING_FLAGS[@]}" -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT" -lpthread \
	-o "$BUILD_DIR/resource_preparation_tests"
"$BUILD_DIR/resource_preparation_tests" 2>&1 | tee "$ARTIFACT_DIR/test-full-o2.txt"

echo "[3/10] Strict C++20 quick compatibility"
"$CXX_BIN" -std=c++20 -O2 "${WARNING_FLAGS[@]}" -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT" -lpthread \
	-o "$BUILD_DIR/resource_preparation_tests_cpp20"
"$BUILD_DIR/resource_preparation_tests_cpp20" --quick \
	2>&1 | tee "$ARTIFACT_DIR/test-cpp20-quick.txt"

echo "[4/10] AddressSanitizer + UndefinedBehaviorSanitizer full stress"
"$CXX_BIN" -std=c++17 -O1 -g -fsanitize=address,undefined \
	-fno-omit-frame-pointer "${WARNING_FLAGS[@]}" \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT" -lpthread \
	-o "$BUILD_DIR/resource_preparation_tests_asan"
timeout 300 "$BUILD_DIR/resource_preparation_tests_asan" \
	2>&1 | tee "$ARTIFACT_DIR/test-asan-ubsan.txt"

echo "[5/10] ThreadSanitizer full concurrency stress"
"$CXX_BIN" -std=c++17 -O1 -g -fsanitize=thread \
	-fno-omit-frame-pointer "${WARNING_FLAGS[@]}" \
	"${INCLUDE_FLAGS[@]}" \
	"$TEST_SOURCE" "$COMPONENT" -lpthread \
	-o "$BUILD_DIR/resource_preparation_tests_tsan"
timeout 300 "$BUILD_DIR/resource_preparation_tests_tsan" \
	2>&1 | tee "$ARTIFACT_DIR/test-tsan.txt"

echo "[6/10] Reproduce the shared-descriptor race on the legacy pattern"
"$CXX_BIN" -std=c++17 -O2 "${WARNING_FLAGS[@]}" -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$RACE_SOURCE" "$COMPONENT" -lpthread \
	-o "$BUILD_DIR/resource_race_repro"
timeout 120 "$BUILD_DIR/resource_race_repro" --count=5000 --threads=64 --rounds=20 \
	2>&1 | tee "$ARTIFACT_DIR/race-repro-o2.txt"

echo "[7/10] Release benchmark with enforced 1.15/1.20 thresholds"
"$CXX_BIN" -std=c++17 -O2 "${WARNING_FLAGS[@]}" -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$BENCH_SOURCE" "$COMPONENT" -lpthread \
	-o "$BUILD_DIR/resource_preparation_bench"
timeout 300 "$BUILD_DIR/resource_preparation_bench" \
	2>&1 | tee "$ARTIFACT_DIR/bench-o2.txt"

echo "[8/10] O3/NDEBUG benchmark"
"$CXX_BIN" -std=c++17 -O3 -DNDEBUG "${WARNING_FLAGS[@]}" -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$BENCH_SOURCE" "$COMPONENT" -lpthread \
	-o "$BUILD_DIR/resource_preparation_bench_o3"
timeout 300 "$BUILD_DIR/resource_preparation_bench_o3" \
	2>&1 | tee "$ARTIFACT_DIR/bench-release-o3.txt"

echo "[9/10] CMake configure, build and CTest"
cmake -S "$ROOT/tests/resource_preparation" -B "$BUILD_DIR/cmake" \
	-DCMAKE_BUILD_TYPE=Release \
	2>&1 | tee "$ARTIFACT_DIR/cmake-configure.txt"
cmake --build "$BUILD_DIR/cmake" --parallel "$(nproc)" \
	2>&1 | tee "$ARTIFACT_DIR/cmake-build.txt"
ctest --test-dir "$BUILD_DIR/cmake" --output-on-failure --timeout 180 \
	2>&1 | tee "$ARTIFACT_DIR/ctest.txt"

echo "[10/10] Three-second recycling/frame soak smoke"
timeout 60 "$BUILD_DIR/resource_preparation_tests" --quick --soak-seconds=3 \
	2>&1 | tee "$ARTIFACT_DIR/soak-smoke.txt"

echo "VERIFY_RESOURCE_PREPARATION_OK"
