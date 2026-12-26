#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later

set -eu
. "$(dirname "$0")/../gpu/env.sh"
SRC=${IDROID_GPU_CHECK:-$REPO/build/gpu-patches}
REPOS=${IDROID_GPU_PATCH_REPOS:-metal2vulkan reims-vgpu}
[ $# -gt 0 ] || set -- series commits
sources() { IDROID_GPU_SRC=$SRC "$REPO/scripts/gpu-sources.sh" "$@"; }
has_repo() { echo " $REPOS " | grep -q " $1 "; }

series() {
    mkdir -p "$SRC"
    local need=$REPOS
    if has_repo reims-vgpu && ! has_repo metal2vulkan; then
        need="metal2vulkan $need"
    fi
    sources $need
    sources $need
    sources save $need
    if [ -n "$(git -C "$REPO" status --porcelain -- gpu/patches)" ]; then
        echo "test-gpu-patches.sh: a save changes gpu/patches:" >&2
        git -C "$REPO" status --short -- gpu/patches >&2
        exit 1
    fi
}

series_blobs() {
    local rev=$1 name=$2 out=$3
    : > "$out"
    if ! git -C "$REPO" cat-file -e "$rev:gpu/patches/$name/series" 2>/dev/null; then
        if git -C "$REPO" ls-tree "$rev" -- "gpu/patches/$name/" | grep -q '\.patch$'; then
            return 1
        fi
        return 0
    fi
    local tmp_tree tmp_ser
    tmp_tree=$(mktemp)
    tmp_ser=$(mktemp)
    git -C "$REPO" ls-tree "$rev" -- "gpu/patches/$name/" > "$tmp_tree"
    git -C "$REPO" show "$rev:gpu/patches/$name/series" > "$tmp_ser"
    if ! awk -v prefix="gpu/patches/$name/" '
        mode == 0 {
            path = $4
            if (index(path, prefix) == 1) {
                rel = substr(path, length(prefix) + 1)
                if (rel ~ /\.patch$/) {
                    patch_count++
                    if (($1 == "100644" || $1 == "100755") && $2 == "blob" &&
                        rel != ".patch" && substr(rel, 1, 1) != "." && substr(rel, 1, 1) != "-") {
                        sha[rel] = $3
                    }
                }
            }
            next
        }
        mode == 1 {
            sub(/\r$/, "")
            sub(/^[ \t]+/, "")
            sub(/[ \t]+$/, "")
            if ($0 == "" || substr($0, 1, 1) == "#") next
            if (!($0 in sha) || ($0 in seen)) { bad = 1; exit 1 }
            seen[$0] = 1
            seen_count++
            print sha[$0], $0
        }
        END { if (bad || seen_count == 0 || seen_count != patch_count) exit 1 }
    ' mode=0 "$tmp_tree" mode=1 "$tmp_ser" > "$out"; then
        rm -f "$tmp_tree" "$tmp_ser"
        return 1
    fi
    rm -f "$tmp_tree" "$tmp_ser"
}

first_changed_patch() {
    local name=$1 base=${IDROID_GPU_PATCH_BASE:-}
    if [ -z "$base" ] || ! git -C "$REPO" rev-parse -q --verify "$base^{commit}" >/dev/null 2>&1; then
        echo 1
        return 0
    fi
    if [ -n "$(git -C "$REPO" status --porcelain -- gpu/patches gpu/sources.lock)" ]; then
        echo 1
        return 0
    fi
    local base_pin cur_pin
    base_pin=$(git -C "$REPO" show "$base:gpu/sources.lock" 2>/dev/null | grep "^$name " || true)
    cur_pin=$(grep "^$name " "$REPO/gpu/sources.lock" || true)
    if [ "$base_pin" != "$cur_pin" ]; then
        echo 1
        return 0
    fi
    if ! git -C "$REPO" diff --quiet "$base" HEAD -- "gpu/patches/$name" ":!gpu/patches/$name/*.patch" ":!gpu/patches/$name/series"; then
        echo 1
        return 0
    fi
    if [ "$name" = reims-vgpu ]; then
        local base_m2v cur_m2v
        base_m2v=$(git -C "$REPO" show "$base:gpu/sources.lock" 2>/dev/null | grep "^metal2vulkan " || true)
        cur_m2v=$(grep "^metal2vulkan " "$REPO/gpu/sources.lock" || true)
        if [ "$base_m2v" != "$cur_m2v" ] || ! git -C "$REPO" diff --quiet "$base" HEAD -- gpu/patches/metal2vulkan; then
            echo 1
            return 0
        fi
    fi
    local tmp_base tmp_head i=1 start=0 b_line h_line
    tmp_base=$(mktemp)
    tmp_head=$(mktemp)
    if ! series_blobs "$base" "$name" "$tmp_base" || ! series_blobs HEAD "$name" "$tmp_head"; then
        rm -f "$tmp_base" "$tmp_head"
        echo 1
        return 0
    fi
    while true; do
        b_line=$(sed -n "${i}p" "$tmp_base")
        h_line=$(sed -n "${i}p" "$tmp_head")
        if [ -z "$h_line" ]; then
            start=0
            break
        fi
        if [ "$b_line" != "$h_line" ]; then
            start=$i
            break
        fi
        i=$((i + 1))
    done
    rm -f "$tmp_base" "$tmp_head"
    echo "$start"
}

commits() {
    local name=$1 dir=$SRC/$1 n=0 failed=0 c start
    shift
    start=$(first_changed_patch "$name")
    if [ "$start" = 0 ]; then
        echo "$name: unchanged since $IDROID_GPU_PATCH_BASE, skipping commits"
        return 0
    fi
    if [ "$start" -gt 1 ]; then
        echo "$name: skipping commits 1..$((start - 1)) (unchanged since $IDROID_GPU_PATCH_BASE)"
    fi
    for c in $(git -C "$dir" rev-list --reverse refs/idroid/base..idroid); do
        n=$((n + 1))
        if [ "$n" -lt "$start" ]; then continue; fi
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
        if has_repo metal2vulkan; then
            if [ ! -d "$SRC/metal2vulkan/.git" ]; then
                echo "test-gpu-patches.sh: no $SRC/metal2vulkan (the series check makes it)" >&2
                exit 1
            fi
            commits metal2vulkan metal2vulkan metal2vulkan-runtime || status=1
        fi
        if has_repo reims-vgpu; then
            for name in reims-vgpu metal2vulkan; do
                if [ ! -d "$SRC/$name/.git" ]; then
                    echo "test-gpu-patches.sh: no $SRC/$name (the series check makes it)" >&2
                    exit 1
                fi
            done
            commits reims-vgpu reims-vgpu-vulkan reims-vgpu-graphics || status=1
        fi
        ;;
    *)
        echo "test-gpu-patches.sh: $what is neither series nor commits" >&2
        exit 2
        ;;
    esac
done
exit $status
