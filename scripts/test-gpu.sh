#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later

set -eu
. "$(dirname "$0")/../gpu/env.sh"
gpu_target
MODE=run
case "${1:-}" in
    --record) MODE=record; RECORD=$2; shift 2 ;;
    --script) MODE=script; SCRIPT=$2; shift 2 ;;
esac
ROOT=$D/root
mkdir -p "$GPU_OUT/tmp"
LIB=$GPU_OUT/host/lib/libreims_vgpu.so
if [ "${IDROID_TARGET:-shell}" = app ]; then
    T=$DEV
    SOCKET=${GPU_SOCKET:-@dev.idroid.panel.gpu-test}
    [ "$GPU_OUT/tmp/libreims_vgpu.so" -nt "$LIB" ] || "$NDK_BIN/llvm-strip" -o "$GPU_OUT/tmp/libreims_vgpu.so" "$LIB"
    LIB=$GPU_OUT/tmp/libreims_vgpu.so
else
    T=$GPU_DEV/test
    SOCKET=${GPU_SOCKET:-@idroid-gpu-test}
fi
IK=$T/ikernel
HOST=$T/bin/gpu-host
B=$ROOT/System/Library/Extensions/reims-graphics.bundle
dsh "mkdir -p $T/bin $T/lib $T/tmp $ROOT/usr/local/bin"
dstop $IK $HOST
dput "$REPO/build/android/ikernel" $IK
dput "$GPU_OUT/host/bin/gpu-host" $HOST
dput "$GPU_OUT/host/bin/reims-vgpu-compile" $T/bin/reims-vgpu-compile
dput "$LIB" $T/lib/libreims_vgpu.so
[ -z "${RECORD:-}" ] || dput "$RECORD" $T/device.igdv
same=1
for f in reims-graphics Info.plist _CodeSignature/CodeResources; do
    [ "$(dsh "md5sum $B/$f 2>/dev/null" | cut -d' ' -f1)" = "$(md5 -q "$GPU_OUT/bundle/reims-graphics.bundle/$f")" ] || same=0
done
if [ $same = 0 ] && [ "${BUNDLE:-}" != keep ]; then
    if dsystem; then
        echo "the root's Metal bundle is not this build's, and its system is running: stop it," >&2
        echo "or give it this build (app: scripts/build-apk.sh, adb install -r, open the app)," >&2
        echo "or BUNDLE=keep for the test with the root's" >&2
        exit 1
    fi
    dsh "mkdir -p $B/_CodeSignature && rm -f $B/wire-version-*"
    for f in $(cd "$GPU_OUT/bundle/reims-graphics.bundle" && find . -type f | sed 's|^\./||'); do
        dput "$GPU_OUT/bundle/reims-graphics.bundle/$f" "$B/$f"
    done
fi
(cd "$REPO/build/guest" && COPYFILE_DISABLE=1 tar cf - --exclude '*.dSYM' .) | adb exec-in $AS tar xf - -C $ROOT/usr/local/bin

{
    cat <<HEAD
T=$T IK=$IK HOST=$HOST ROOT=$ROOT SOCKET=$SOCKET
HOST_FLAGS='${HOST_FLAGS--v}'
HEAD
    cat <<'BODY'
cd $T || exit 1
host_start() {
    rm -f test-host.log
    HOME=$T TMPDIR=$T/tmp $HOST $HOST_FLAGS $SOCKET > test-host.log 2>&1 < /dev/null &
    H=$!
    i=0; until grep -q 'listening on' test-host.log 2>/dev/null || [ $i -ge 100 ]; do sleep 0.1; i=$((i+1)); done
    grep -q 'listening on' test-host.log || { echo 'the host did not start'; cat test-host.log; exit 1; }
}
host_stop() { kill $H 2>/dev/null; }
mkdir -p s0
BODY
    case $MODE in
        record) echo '$IK --root $ROOT --scratch $T/s0 --panel-port 0 --gpu-record $T/device.igdv "$@" > guest.log 2>&1; echo "exit $?"' ;;
        run) echo 'host_start; $IK --root $ROOT --scratch $T/s0 --panel-port 0 --gpu $SOCKET "$@" > guest.log 2>&1; echo "exit $?"; sleep 1; host_stop' ;;
        script) cat "$SCRIPT" ;;
    esac
} > "$GPU_OUT/tmp/test.sh"
adb push -q "$GPU_OUT/tmp/test.sh" /data/local/tmp/idroid-gpu-test.sh
adb shell $AS sh /data/local/tmp/idroid-gpu-test.sh "$@"
adb shell rm -f /data/local/tmp/idroid-gpu-test.sh
adb exec-out $AS cat $T/guest.log > "$GPU_OUT/guest.log" 2>/dev/null || true
adb exec-out $AS cat $T/test-host.log > "$GPU_OUT/host.log" 2>/dev/null || true
