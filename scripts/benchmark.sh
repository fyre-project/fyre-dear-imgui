#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build-release"
STARTER_BUILD_DIR="${ROOT_DIR}/build-starter"

BUILD_LOG="$(mktemp)"
STARTER_LOG="$(mktemp)"
trap 'rm -f "${BUILD_LOG}" "${STARTER_LOG}"' EXIT

echo "=== [1/6] Configuring Release build (${BUILD_DIR}) ==="
CMAKE_EXTRA=()
if [[ -d "${ROOT_DIR}/build/_deps/imgui-src" ]]; then
    CMAKE_EXTRA+=("-DFYRE_IMGUI_SOURCE_DIR=${ROOT_DIR}/build/_deps/imgui-src")
fi
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja -DCMAKE_BUILD_TYPE=Release "${CMAKE_EXTRA[@]}"

echo "=== [2/6] Building Release targets (checking for 0 compiler/linker warnings) ==="
cmake --build "${BUILD_DIR}" 2>&1 | tee "${BUILD_LOG}"
if grep -iE "warning:" "${BUILD_LOG}" >/dev/null 2>&1; then
    echo "FAIL: Compiler or linker warnings detected in Release build!"
    exit 1
fi
echo "PASS: Release build completed with 0 compiler/linker warnings."

echo "=== [3/6] Building standalone Example/FyreStarter in Release (checking for 0 warnings) ==="
IMGUI_SRC="${BUILD_DIR}/_deps/imgui-src"
if [[ ! -d "${IMGUI_SRC}" && -d "${ROOT_DIR}/build/_deps/imgui-src" ]]; then
    IMGUI_SRC="${ROOT_DIR}/build/_deps/imgui-src"
fi
cmake -S "${ROOT_DIR}/Example/FyreStarter" -B "${STARTER_BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DFYRE_IMGUI_SOURCE_DIR="${IMGUI_SRC}"
cmake --build "${STARTER_BUILD_DIR}" 2>&1 | tee "${STARTER_LOG}"
if grep -iE "warning:" "${STARTER_LOG}" >/dev/null 2>&1; then
    echo "FAIL: Compiler or linker warnings detected in Example/FyreStarter Release build!"
    exit 1
fi
"${STARTER_BUILD_DIR}/fyre_starter"
echo "PASS: Example/FyreStarter Release build & execution completed with 0 warnings."

echo "=== [4/6] Running Release CTest suite ==="
ctest --test-dir "${BUILD_DIR}" --output-on-failure

echo "=== [5/6] Running 200-op RenderCommit burst & microbenchmark telemetry ==="
"${BUILD_DIR}/libs/fyre-showcase-kit/fyre_showcase_tests" testBenchmark200OpBurst

echo "=== [6/6] Auditing Release privacy linkage & debug-symbol stripping ==="
APP_BIN="${BUILD_DIR}/app/fyre_showcase"
STARTER_BIN="${STARTER_BUILD_DIR}/fyre_starter"
CORE_LIB="${BUILD_DIR}/libs/fyre-dear-imgui/libfyre_dear_imgui.a"

for bin in "${APP_BIN}" "${STARTER_BIN}"; do
    if [[ ! -x "${bin}" ]]; then
        echo "FAIL: Release binary not found at ${bin}"
        exit 1
    fi
    if command -v otool >/dev/null 2>&1; then
        LINK_OUT="$(otool -L "${bin}")"
    elif command -v ldd >/dev/null 2>&1; then
        LINK_OUT="$(ldd "${bin}")"
    else
        echo "FAIL: Neither otool nor ldd is available to audit linkage."
        exit 1
    fi

    FORBIDDEN_LIBS="CoreLocation|CoreMotion|UserNotifications|AVFoundation|Contacts|Photos|fyre_location|fyre_motion|fyre_notifications|QtPositioning|QtSensors|QtDBus"
    if echo "${LINK_OUT}" | grep -E "${FORBIDDEN_LIBS}" >/dev/null 2>&1; then
        echo "FAIL: ${bin} links forbidden opt-in privacy library:"
        echo "${LINK_OUT}" | grep -E "${FORBIDDEN_LIBS}"
        exit 1
    fi
done
echo "PASS: fyre_showcase and fyre_starter have ZERO privacy/sensor/notification library linkage."

FORBIDDEN_DX_SYMBOLS="FyreDiagnosticsOverlay|FyreNodeHighlightOverlay|DevToolsServer|dispatchMcpTool|FyreLocationCapability|FyreMotionCapability|FyreNotificationsCapability"
for artifact in "${APP_BIN}" "${STARTER_BIN}" "${CORE_LIB}"; do
    if nm "${artifact}" 2>/dev/null | grep -E "${FORBIDDEN_DX_SYMBOLS}" >/dev/null 2>&1; then
        echo "FAIL: Release artifact ${artifact} contains stripped debug-only DX/DevTools or opt-in privacy symbols!"
        nm "${artifact}" 2>/dev/null | grep -E "${FORBIDDEN_DX_SYMBOLS}" || true
        exit 1
    fi
done
echo "PASS: Release binaries and libfyre_dear_imgui.a contain 0 debug-only DX/DevTools symbols."

echo "=== ALL RELEASE BENCHMARK & HARDENING AUDIT CHECKS PASSED ==="
