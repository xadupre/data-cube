#!/usr/bin/env bash
# Installs data_cube locally and builds every standalone example of this
# directory against that installation, then runs them.
#
# Usage (from the repository root or from examples/):
#   bash examples/build.sh [install-prefix] [lib-build-dir] [examples-build-root]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

INSTALL_PREFIX="${1:-${REPO_ROOT}/build/install-examples}"
LIB_BUILD_DIR="${2:-${REPO_ROOT}/build/examples-lib}"
EXAMPLES_BUILD_ROOT="${3:-${REPO_ROOT}/build/examples}"
BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}"
JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)"

echo "=== Installing data_cube (${BUILD_TYPE}) into ${INSTALL_PREFIX} ==="
cmake -S "${REPO_ROOT}" -B "${LIB_BUILD_DIR}" -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
    -DDATA_CUBE_BUILD_PYTHON=OFF -DCMAKE_INSTALL_PREFIX="${INSTALL_PREFIX}"
cmake --build "${LIB_BUILD_DIR}" --config "${BUILD_TYPE}" --parallel "${JOBS}"
cmake --install "${LIB_BUILD_DIR}" --config "${BUILD_TYPE}"

for example_dir in "${SCRIPT_DIR}"/*/; do
    [ -f "${example_dir}/CMakeLists.txt" ] || continue
    example_name="$(basename "${example_dir}")"
    example_build_dir="${EXAMPLES_BUILD_ROOT}/${example_name}"
    echo "=== Building and running ${example_name} ==="
    cmake -S "${example_dir}" -B "${example_build_dir}" -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
        -DCMAKE_PREFIX_PATH="${INSTALL_PREFIX}"
    cmake --build "${example_build_dir}" --config "${BUILD_TYPE}" --parallel "${JOBS}"
    ctest --test-dir "${example_build_dir}" -C "${BUILD_TYPE}" --output-on-failure
done
