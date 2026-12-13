#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${FYRE_BUILD_DIR:-$ROOT_DIR/build}"
BUILD_TYPE="${FYRE_BUILD_TYPE:-Debug}"

CMD="${1:-run}"
shift || true

ensure_built() {
    cmake -S "$ROOT_DIR" -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
    cmake --build "$BUILD_DIR"
}

case "$CMD" in
    build)
        ensure_built
        ;;
    test)
        ensure_built
        ctest --test-dir "$BUILD_DIR" --output-on-failure
        ;;
    run)
        ensure_built
        exec "$BUILD_DIR/app/fyre_showcase" "$@"
        ;;
    screenshot)
        ensure_built
        ROUTE="/vss"
        OUT="/tmp/fyre-dear-imgui-screenshot.png"
        EXTRA_ARGS=()
        while [[ $# -gt 0 ]]; do
            case "$1" in
                --route)
                    ROUTE="$2"
                    shift 2
                    ;;
                --route=*)
                    ROUTE="${1#--route=}"
                    shift
                    ;;
                --out|--screenshot)
                    OUT="$2"
                    shift 2
                    ;;
                --out=*|--screenshot=*)
                    OUT="${1#*=}"
                    shift
                    ;;
                *)
                    EXTRA_ARGS+=("$1")
                    shift
                    ;;
            esac
        done
        exec "$BUILD_DIR/app/fyre_showcase" --route "$ROUTE" --screenshot "$OUT" "${EXTRA_ARGS[@]}"
        ;;
    *)
        echo "Usage: $0 {build|test|run|screenshot} [fyre_showcase options...]" >&2
        exit 1
        ;;
esac
