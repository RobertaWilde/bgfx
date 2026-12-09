#!/usr/bin/env bash
# One-command acceptance + performance check for the flip-free rotation
# interpolation used by the mass-instance path.
#
#   tests/rotation/run.sh
#
# Builds a dependency-free C++17 harness with the host compiler and runs it.
# Exit status is the acceptance result (0 = all requirements met).
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
CXX="${CXX:-g++}"
BUILD_DIR="${BUILD_DIR:-${TMPDIR:-/tmp}/bgfx-rotation-acceptance}"
mkdir -p "${BUILD_DIR}"
BIN="${BUILD_DIR}/rotation_acceptance"

echo "[run.sh] compiler: $(${CXX} --version | head -1)"
echo "[run.sh] header:   ${REPO_ROOT}/examples/common/instance_rotation.h"

${CXX} -std=c++17 -O3 -Wall -Wextra -Wpedantic \
	-I"${REPO_ROOT}/examples/common" \
	"${SCRIPT_DIR}/rotation_acceptance.cpp" \
	-o "${BIN}" || {
		echo "[run.sh] BUILD_FAILED"
		exit 2
	}

"${BIN}" "$@"
rc=$?
echo "[run.sh] acceptance exit code: ${rc}"
exit "${rc}"
