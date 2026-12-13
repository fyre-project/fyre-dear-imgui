#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEST_DIR="$ROOT_DIR/third_party/crane-mock"
LOCAL_DIST="${CRANE_MOCK_DIST:-$ROOT_DIR/../crane-mock/dist}"
RELEASE_REPO="${CRANE_MOCK_REPO:-fyre-project/crane-mock}"
RELEASE_TAG="${CRANE_MOCK_VERSION:-v0.2.0}"

PLATFORMS=(
    macos-arm64
    macos-x86_64
    linux-x86_64
    linux-aarch64
)

mkdir -p "$DEST_DIR/include"
for platform in "${PLATFORMS[@]}"; do
    mkdir -p "$DEST_DIR/lib/$platform"
done

sync_from_dir() {
    local dist_dir="$1"
    if [[ ! -f "$dist_dir/include/crane_mock.h" ]]; then
        echo "Error: missing $dist_dir/include/crane_mock.h" >&2
        return 1
    fi

    cp "$dist_dir/include/crane_mock.h" "$DEST_DIR/include/crane_mock.h"
    for platform in "${PLATFORMS[@]}"; do
        local src="$dist_dir/native/$platform/libcrane_mock.a"
        if [[ ! -f "$src" ]]; then
            echo "Error: missing $src" >&2
            return 1
        fi
        cp "$src" "$DEST_DIR/lib/$platform/libcrane_mock.a"
    done
    echo "Synced crane-mock artifacts from $dist_dir -> $DEST_DIR"
}

sync_from_github_release() {
    local tmp_dir
    tmp_dir="$(mktemp -d)"
    trap 'rm -rf "$tmp_dir"' EXIT

    local base_url
    if [[ "$RELEASE_TAG" == "latest" ]]; then
        base_url="https://github.com/$RELEASE_REPO/releases/latest/download"
    else
        base_url="https://github.com/$RELEASE_REPO/releases/download/$RELEASE_TAG"
    fi

    echo "Local dist not found at $LOCAL_DIST; downloading from $base_url..."
    curl -fsSL "$base_url/crane_mock.h" -o "$DEST_DIR/include/crane_mock.h"
    for platform in "${PLATFORMS[@]}"; do
        local archive="crane-mock-native-${platform}.tar.gz"
        if curl -fsSL "$base_url/$archive" -o "$tmp_dir/$archive" 2>/dev/null; then
            tar -xzf "$tmp_dir/$archive" -C "$tmp_dir"
            local found
            found="$(find "$tmp_dir" -name 'libcrane_mock.a' -print -quit)"
            if [[ -z "$found" ]]; then
                echo "Error: libcrane_mock.a not found inside $archive" >&2
                return 1
            fi
            cp "$found" "$DEST_DIR/lib/$platform/libcrane_mock.a"
            rm -rf "$tmp_dir"/*
        else
            curl -fsSL "$base_url/libcrane_mock-${platform}.a" -o "$DEST_DIR/lib/$platform/libcrane_mock.a"
        fi
    done
    echo "Downloaded crane-mock artifacts from GitHub Releases -> $DEST_DIR"
}

if [[ -d "$LOCAL_DIST" && -f "$LOCAL_DIST/include/crane_mock.h" ]]; then
    sync_from_dir "$LOCAL_DIST"
else
    sync_from_github_release
fi
