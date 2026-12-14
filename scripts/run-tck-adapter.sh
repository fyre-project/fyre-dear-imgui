#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export FYRE_TCK_DIR="${FYRE_TCK_DIR:-${ROOT_DIR}/../fyre-tck}"
BUILD_DIR="${FYRE_TCK_BUILD_DIR:-${ROOT_DIR}/build/tck}"

if [[ ! -d "${FYRE_TCK_DIR}/fixtures" ]]; then
    echo "ERROR: FYRE_TCK_DIR fixtures not found at ${FYRE_TCK_DIR}/fixtures" >&2
    exit 1
fi

CMAKE_EXTRA=()
if [[ -d "${ROOT_DIR}/build/_deps/imgui-src" ]]; then
    CMAKE_EXTRA+=("-DFYRE_IMGUI_SOURCE_DIR=${ROOT_DIR}/build/_deps/imgui-src")
fi

cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=ON \
    -DFYRE_TCK_DIR="${FYRE_TCK_DIR}" \
    "${CMAKE_EXTRA[@]}" >/dev/null

cmake --build "${BUILD_DIR}" --target fyre_dear_imgui_tck_test >/dev/null

"${BUILD_DIR}/fyre_dear_imgui_tck_test"
