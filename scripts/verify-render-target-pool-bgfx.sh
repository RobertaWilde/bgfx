#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

ARTIFACT_DIR="$ROOT/artifacts"
BIN_DIR="${RENDER_TARGET_POOL_BGFX_BUILD_DIR:-/tmp/uid76671-render-target-pool-bgfx}"
mkdir -p "$ARTIFACT_DIR" "$BIN_DIR"

echo "[1/4] Generate and build bgfx/bimg release static libraries"
make .build/projects/gmake-linux-gcc
make -R -C .build/projects/gmake-linux-gcc bgfx bimg config=release64 -j"$(nproc)"

BGFX_LIB="$ROOT/.build/linux64_gcc/bin/libbgfxRelease.a"
BIMG_LIB="$ROOT/.build/linux64_gcc/bin/libbimgRelease.a"
BX_LIB="$ROOT/.build/linux64_gcc/bin/libbxRelease.a"
SYSTEM_LIBS=(-lpthread -ldl -lrt -lX11 -lGL)
INCLUDE_FLAGS=(-I"$ROOT/examples/common" -I"$ROOT/include")
COMPONENT="$ROOT/examples/common/render_target_pool.cpp"

echo "[2/4] Link adapter smoke against real bgfx"
g++ -std=c++17 -O2 -Wall -Wextra -Wshadow -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$ROOT/tests/render_target_pool/bgfx_adapter_link_smoke.cpp" \
	"$COMPONENT" \
	-Wl,--start-group "$BGFX_LIB" "$BIMG_LIB" "$BX_LIB" -Wl,--end-group \
	"${SYSTEM_LIBS[@]}" \
	-o "$BIN_DIR/bgfx_adapter_link_smoke" \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-bgfx-link.txt"
"$BIN_DIR/bgfx_adapter_link_smoke"

echo "[3/4] Run Noop bgfx acquire/reuse/destroy smoke"
g++ -std=c++17 -O2 -Wall -Wextra -Wshadow -Werror \
	"${INCLUDE_FLAGS[@]}" \
	"$ROOT/tests/render_target_pool/bgfx_adapter_runtime_smoke.cpp" \
	"$COMPONENT" \
	-Wl,--start-group "$BGFX_LIB" "$BIMG_LIB" "$BX_LIB" -Wl,--end-group \
	"${SYSTEM_LIBS[@]}" \
	-o "$BIN_DIR/bgfx_adapter_runtime_smoke" \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-bgfx-runtime-build.txt"
"$BIN_DIR/bgfx_adapter_runtime_smoke" \
	2>&1 | tee "$ARTIFACT_DIR/render-target-pool-bgfx-runtime.txt"

echo "[4/4] Done"
echo "VERIFY_RENDER_TARGET_POOL_BGFX_OK"
