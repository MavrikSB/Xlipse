# SPDX-License-Identifier: GPL-3.0-or-later

REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
GPU_SRC=${IDROID_GPU_SRC:-$REPO/work/src}
RVG=$GPU_SRC/reims-vgpu
M2V=$GPU_SRC/metal2vulkan
GPU_OUT=$REPO/build/gpu
GPU_DEV=/data/local/tmp/idroid-gpu
NDK=${ANDROID_NDK:-$HOME/dev/env/android-sdk/ndk/29.0.14206865}
NDK_BIN=$(echo "$NDK"/toolchains/llvm/prebuilt/*/bin)
case ${IDROID_HOST_OS:-$(uname -s)} in
    MINGW*|MSYS*|CYGWIN*|Windows_NT)
        NDK_CC=aarch64-linux-android33-clang.cmd
        NDK_CXX=aarch64-linux-android33-clang++.cmd ;;
    *)
        NDK_CC=aarch64-linux-android33-clang
        NDK_CXX=aarch64-linux-android33-clang++ ;;
esac
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=$NDK_BIN/$NDK_CC
export CC_aarch64_linux_android=$NDK_BIN/$NDK_CC
export CXX_aarch64_linux_android=$NDK_BIN/$NDK_CXX
export AR_aarch64_linux_android=$NDK_BIN/llvm-ar

gpu_check_m2v() {
    [ -d "$M2V" ] && return 0
    echo "gpu: the metal2vulkan working copy is not where the build expects it:" >&2
    echo "gpu:   $M2V does not exist." >&2
    for d in "$GPU_SRC"/*; do
        [ -d "$d" ] || continue
        case "$(basename "$d")" in
            metal2vulkan*) echo "gpu:   $d looks like it." >&2 ;;
        esac
    done
    echo "gpu:   The name matters: reims-vgpu's patch series points Cargo at" >&2
    echo "gpu:   ../metal2vulkan/crates/…, and with any other name Cargo builds the" >&2
    echo "gpu:   pinned git source instead of the patched working copy." >&2
    echo "gpu:   Rename it to metal2vulkan, or point IDROID_GPU_SRC at its parent." >&2
    return 1
}

gpu_target() {
    : "${ANDROID_SERIAL:?the device}"
    . "$REPO/scripts/device.sh"
    if [ "${IDROID_TARGET:-shell}" = app ]; then
        IOS_LOG=$D/ikernel.log HOST_LOG=$D/gpu-host.log
    else
        IOS_LOG=$D/boot.log HOST_LOG=$GPU_DEV/host.log
    fi
    if ! dsh "[ -e $D/root/sbin/launchd ]"; then
        echo "no firmware in $D/root on $ANDROID_SERIAL (IDROID_TARGET=${IDROID_TARGET:-shell}; app: the app's own)" >&2
        exit 1
    fi
}
