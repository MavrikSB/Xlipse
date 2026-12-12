#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later

set -eu
. "$(dirname "$0")/../gpu/env.sh"
SRC=${IDROID_GPU_CHECK:-$REPO/build/gpu-patches}
[ $# -gt 0 ] || set -- series commits
sources() { IDROID_GPU_SRC=$SRC "$REPO/scripts/gpu-sources.sh" "$@"; }

series() {
    mkdir -p "$SRC"
    sources reims-vgpu metal2vulkan
    sources reims-vgpu metal2vulkan
    sources save reims-vgpu metal2vulkan
    if [ -n "$(git -C "$REPO" status --porcelain -- gpu/patches)" ]; then
        echo "test-gpu-patches.sh: a save changes gpu/patches:" >&2
        git -C "$REPO" status --short -- gpu/patches >&2
        exit 1
    fi
}

commits() {
    local name=$1 dir=$SRC/$1 n=0 failed=0 c
    shift
    for c in $(git -C "$dir" rev-list --reverse refs/idroid/base..idroid); do
        n=$((n + 1))
        git -C "$dir" checkout -q --detach "$c"
        if (cd "$dir" && CARGO_TARGET_DIR=$SRC/target-$name cargo check -q --tests \
            $(printf -- '-p %s ' "$@")) > "$SRC/check.log" 2>&1; then
            printf '%s %2d ok    %s\n' "$name" "$n" "$(git -C "$dir" log -1 --format=%s)"
        else
            printf '%s %2d FAIL  %s\n' "$name" "$n" "$(git -C "$dir" log -1 --format=%s)"
            grep -E -A12 '^error' "$SRC/check.log" | head -60
            failed=1
        fi
    done
    git -C "$dir" checkout -q idroid
    return $failed
}

status=0
for what in "$@"; do
    case $what in
    series) series ;;
    commits)
        for name in reims-vgpu metal2vulkan; do
            if [ ! -d "$SRC/$name/.git" ]; then
                echo "test-gpu-patches.sh: no $SRC/$name (the series check makes it)" >&2
                exit 1
            fi
        done
        commits metal2vulkan metal2vulkan metal2vulkan-runtime || status=1
        commits reims-vgpu reims-vgpu-vulkan reims-vgpu-graphics || status=1
        ;;
    *)
        echo "test-gpu-patches.sh: $what is neither series nor commits" >&2
        exit 2
        ;;
    esac
done
exit $status
