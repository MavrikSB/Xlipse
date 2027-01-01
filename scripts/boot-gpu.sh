#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later

set -eu
. "$(dirname "$0")/../gpu/env.sh"
: "${ANDROID_SERIAL:?the device to boot on}"
D=/data/local/tmp/idroid
M=$GPU_DEV
B=$D/root/System/Library/Extensions/reims-graphics.bundle
SOCKET=${GPU_SOCKET:-@idroid-gpu}
TMP=$GPU_OUT/tmp
mkdir -p "$TMP"
adb shell "mkdir -p $M/bin $M/lib $M/tmp"
printf "pkill -9 -f 'ikernel --root'\nsleep 1\npkill -9 -f 'ikernel --root'\nsleep 1\npgrep -f 'ikernel --root' > /dev/null && sh $D/kill-guests.sh\ntrue\n" > "$TMP/kill-fast.sh"
adb push -q "$TMP/kill-fast.sh" $M/kill-fast.sh
adb push -q "$REPO/scripts/kill-guests.sh" $D/kill-guests.sh
adb shell "sh $M/kill-fast.sh; host() { grep -q gpu-host /proc/\$1/cmdline 2>/dev/null; }; \
  if [ -f $M/host.pid ]; then p=\$(cat $M/host.pid); \
  if host \$p; then kill \$p 2>/dev/null; \
  i=0; while host \$p && [ \$i -lt 30 ]; do sleep 0.1; i=\$((i+1)); done; \
  host \$p && kill -9 \$p 2>/dev/null; \
  i=0; while host \$p && [ \$i -lt 20 ]; do sleep 0.1; i=\$((i+1)); done; \
  if host \$p; then echo \"the old host (\$p) did not end\"; exit 1; fi; fi; fi; \
  rm -f $M/host.pid" || exit 1
[ "${1:-}" = stop ] && exit 0
GPU="--gpu $SOCKET --gpu-not cameracaptured --system-env CA_DISABLE_PRECOMPILED_PIPELINES=1 --system-env CA_DISABLE_COMPRESSED_CG_IMAGES=1 --system-env RB_DISABLE_GPU=1 --system-env CA_DISABLE_COMPUTE_BLUR=1 --system-env CA_DISABLE_BACKDROP_COMPUTE=1 --system-env CA_DISABLE_COMPUTE_COPY_BASE_MIP=1 --system-env CA_DISABLE_COMPUTE_DOWNSAMPLE_BLUR=1"
GPU="$GPU --system-env CA_VIBRANT_CLAMP_LIMIT=1"
GPU="$GPU --system-env CA_DISPLAY_EDR_HEADROOM=1.0 --system-env CA_DISABLE_HDR_DISPLAY_COMPENSATION=1"
if [ "${1:-}" = --sw ]; then GPU=; shift; fi
if [ -n "$GPU" ]; then
    R=${REFRESH:-$(adb shell dumpsys display 2>/dev/null | grep -a -o 'supportedRefreshRates \[[^]]*' | head -1 |
        tr -c '0-9.\n' ' ' | tr ' ' '\n' | sort -n | tail -1 | cut -d. -f1)}
    [ -n "$R" ] && [ "$R" -gt 60 ] && GPU="$GPU --refresh $R"
fi
DLINK=
if [ -n "$GPU" ] && [ "${DISPLAY_LINK:-1}" != 0 ] && adb shell pm path dev.idroid.panel 2>/dev/null | grep -q '^package:'; then
    cat > "$TMP/relay.sh" <<'RELAY'
P=$(pm path dev.idroid.panel | sed -n 's/^package://p' | head -1)
[ -n "$P" ] || exit 4
exec run-as dev.idroid.panel "${P%/base.apk}/lib/arm64/libidroidrelay.so" "$1"
RELAY
    adb push -q "$TMP/relay.sh" $M/relay.sh
    DLINK="--display 'sh $M/relay.sh'"
fi
adb push -q "$REPO/build/android/ikernel" $D/ikernel
IDROID_TARGET=shell
export IDROID_TARGET
. "$REPO/scripts/device.sh"
resolve_island_fill "$@"
if [ -z "$IDROID_ISLAND_SCRATCH" ]; then
    island_arg=no
    [ -n "$IDROID_ISLAND_FILL" ] && island_arg=yes
    pkg_arg=""
    [ -n "$IDROID_ISLAND_PACKAGES" ] && pkg_arg="-packages"
    "$REPO/scripts/build-fwprep.sh" android >/dev/null
    dput "$REPO/build/android/fwprep" "$DEV/fwprep"
    adb shell "$DEV/fwprep job -root $D/root $pkg_arg -island-fill $island_arg" >/dev/null
fi
if [ -n "$GPU" ]; then
    adb shell "mkdir -p $B/_CodeSignature"
    adb push -q "$GPU_OUT/host/bin/gpu-host" "$GPU_OUT/host/bin/reims-vgpu-compile" $M/bin/
    adb push -q "$GPU_OUT/host/lib/libreims_vgpu.so" $M/lib/
    for f in reims-graphics Info.plist wire-version-3 _CodeSignature/CodeResources; do
        adb push -q "$GPU_OUT/bundle/reims-graphics.bundle/$f" "$B/$f"
    done
    adb shell "cd $M && rm -f host.log && (${HOST_ENV:-} HOME=$M TMPDIR=$M/tmp setsid bin/gpu-host ${HOST_FLAGS--v} $DLINK $SOCKET > host.log 2>&1 < /dev/null & echo \$! > host.pid); \
      i=0; until grep -q 'listening on' host.log 2>/dev/null || [ \$i -ge 100 ]; do sleep 0.1; i=\$((i+1)); done; \
      grep -q 'listening on' host.log || { echo 'the host did not start'; cat host.log; exit 1; }"
fi
adb shell "cd $D && (${IKERNEL_ENV:-} setsid ./ikernel --root root $GPU $* /sbin/launchd > boot.log 2>&1 < /dev/null &)"
echo "booting ${GPU:+with the GPU}"
