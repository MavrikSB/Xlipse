#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later

set -eu
. "$(dirname "$0")/../gpu/env.sh"
DIST=$GPU_OUT/dist
T=aarch64-linux-android

build_lib() {
    gpu_check_m2v
    (cd "$RVG" &&
        cargo rustc --release --target $T -p reims-vgpu-c --lib --crate-type cdylib \
            --no-default-features --features vulkan -- -C link-arg=-Wl,-soname,libreims_vgpu.so &&
        cargo build --release --target $T -p reims-vgpu-c -p reims-vgpu-vulkan \
            --no-default-features --features reims-vgpu-c/vulkan --bin reims-vgpu-compile)
    rm -rf "$DIST/include/kext"
    mkdir -p "$DIST/lib" "$DIST/bin" "$DIST/include/kext"
    cp "$RVG/target/$T/release/libreims_vgpu_c.so" "$DIST/lib/libreims_vgpu.so"
    cp "$RVG/target/$T/release/reims-vgpu-compile" "$DIST/bin/"
    cp "$RVG/crates/reims-vgpu-c/include/reims_vgpu.h" "$DIST/include/"
    cp "$RVG/crates/reims-vgpu-graphics/include"/*.h "$DIST/include/"
    cp "$RVG/guest/kext/src"/*.hpp "$DIST/include/kext/"
    "$CC_aarch64_linux_android" -std=c11 -Wall -Wextra -Werror -pedantic -I "$DIST/include" \
        "$RVG/crates/reims-vgpu-c/tests/c/harness.c" -L "$DIST/lib" -lreims_vgpu \
        -Wl,-rpath,'$ORIGIN/../lib' -o "$DIST/bin/harness"
    echo "built $DIST"
}

build_bundle() {
    local SRC=$RVG/guest/bundle OUT=$GPU_OUT/bundle COMPAT=$REPO/gpu/bundle/compat
    local SDK MIN=${IOS_MIN:-27.0} JOBS=${JOBS:-10} OBJ=$GPU_OUT/bundle/obj
    SDK=$(xcrun --sdk iphoneos --show-sdk-path)
    mkdir -p "$OBJ"
    local COMMON="-arch arm64e -isysroot $SDK -miphoneos-version-min=$MIN -std=c++17 -Os -Wall -Wextra -Werror \
      -Wno-unused-parameter -I $COMPAT -I $SRC/src -I $RVG/crates/reims-vgpu-graphics/include"
    local OBJC="-fobjc-arc -Wno-unguarded-availability-new -Wno-deprecated-declarations \
      -Wno-objc-protocol-method-implementation -include $COMPAT/RgfxIOSPrefix.h \
      -Wno-protocol -Wno-incomplete-implementation -Wno-objc-protocol-property-synthesis"
    local CORE="RgfxObjectModel RgfxCaps RgfxRingWriter RgfxSerializer RgfxEncoder RgfxWireLayout RgfxRegion
      RgfxReplyReader RgfxLibraryKey RgfxCompletionThread RgfxFunctionConstants RgfxBinaryArchiveFile
      RgfxAirArguments RgfxKnownPipelines RgfxSlabs RgfxIcbSlotTable RgfxLibraryStream
      RgfxMetallibWriter RgfxGLLowering RgfxClMode RgfxLog RgfxFilePages RgfxMemoryShadow RgfxFiles
      RgfxVideoDriver RgfxVideoH264 RgfxVideoH265"
    compile() {
        local src=$1 name
        name=$(basename "${src%.*}")
        if xcrun clang++ $COMMON $2 -ferror-limit=0 -c "$src" -o "$OBJ/$name.o" > "$OBJ/$name.log" 2>&1; then
            echo "ok $name"
        else
            echo "FAIL $name $(grep -c ' error: ' "$OBJ/$name.log")"
        fi
    }
    rm -f "$OBJ"/*.o
    : > "$OBJ/status.txt"
    local running=0 name src
    for name in $CORE; do
        compile "$SRC/src/$name.cpp" "" >> "$OBJ/status.txt" &
        running=$((running + 1)); [ "$running" -lt "$JOBS" ] || { wait; running=0; }
    done
    for src in "$SRC"/src/*.mm; do
        compile "$src" "$OBJC" >> "$OBJ/status.txt" &
        running=$((running + 1)); [ "$running" -lt "$JOBS" ] || { wait; running=0; }
    done
    wait
    sort "$OBJ/status.txt" | grep FAIL || true
    echo "compiled: $(grep -c '^ok' "$OBJ/status.txt") ok, $(grep -c '^FAIL' "$OBJ/status.txt" || true) failed (logs in $OBJ)"
    ! grep -q '^FAIL' "$OBJ/status.txt" || exit 1

    local B=$OUT/reims-graphics.bundle WIRE
    rm -rf "$B"; mkdir -p "$B"
    xcrun clang++ -arch arm64e -isysroot "$SDK" -miphoneos-version-min="$MIN" -fobjc-arc \
        -Wl,-objc_stubs_small -bundle -undefined dynamic_lookup \
        -framework Metal -framework Foundation -framework IOKit -framework IOSurface \
        -F "$COMPAT" -framework IOGPU "$OBJ"/*.o -o "$B/reims-graphics"
    WIRE=$(sed -n 's/^#define RGFX_VERSION \([0-9][0-9]*\)$/\1/p' \
        "$RVG/crates/reims-vgpu-graphics/include/reims_graphics_wire.h")
    sed -e 's/MacOSX/iPhoneOS/' "$SRC/Info.plist" > "$B/Info.plist"
    : > "$B/wire-version-$WIRE"
    codesign --force --sign - "$B"
    echo "built $B (wire $WIRE)"
    local W=$GPU_OUT/bundle-watch/reims-graphics.bundle
    rm -rf "$W"; mkdir -p "$W"
    xcrun clang -arch arm64e -isysroot "$SDK" -miphoneos-version-min="$MIN" -fobjc-arc -Os -Wall -Werror \
        -c "$COMPAT/watch/RgfxWatchCompat.m" -o "$OBJ/watch-compat.obj"
    xcrun clang++ -arch arm64e -isysroot "$SDK" -miphoneos-version-min="$MIN" -fobjc-arc \
        -Wl,-objc_stubs_small -bundle -undefined dynamic_lookup \
        -framework Metal -framework Foundation -framework IOKit -framework IOSurface \
        -F "$COMPAT" -framework IOGPU "$OBJ"/*.o "$OBJ/watch-compat.obj" -o "$W/reims-graphics.ios"
    xcrun vtool -set-build-version watchos "${WATCHOS_MIN:-27.0}" "${WATCHOS_MIN:-27.0}" -replace \
        -output "$W/reims-graphics" "$W/reims-graphics.ios"
    rm "$W/reims-graphics.ios"
    sed -e 's/MacOSX/WatchOS/' "$SRC/Info.plist" > "$W/Info.plist"
    : > "$W/wire-version-$WIRE"
    codesign --force --sign - "$W"
    echo "built $W"
    local M=$GPU_OUT/bundle-mac
    rm -rf "$M"; mkdir -p "$M"
    make -C "$SRC" -j"$JOBS" BUILD="$M/build" PACKAGE_ARCHS="arm64e arm64" package
    cp -R "$M/build/package/reims-graphics.bundle" "$M/reims-graphics.bundle"
    rm -rf "$M/build"
    echo "built $M/reims-graphics.bundle"
}

build_host() {
    local H=$GPU_OUT/host
    local wire_inc=$DIST/include kext_inc=$DIST/include/kext
    if [ -d "$RVG/crates/reims-vgpu-graphics/include" ]; then
        wire_inc=$RVG/crates/reims-vgpu-graphics/include
    fi
    if [ -d "$RVG/guest/kext/src" ]; then
        kext_inc=$RVG/guest/kext/src
    fi
    mkdir -p "$H/bin" "$H/lib"
    cp "$DIST/lib/libreims_vgpu.so" "$H/lib/"
    cp "$DIST/bin/reims-vgpu-compile" "$H/bin/"
    "$CXX_aarch64_linux_android" -std=c++17 -O2 -g -Wall -Wextra -Werror -Wno-unused-parameter \
        -I "$wire_inc" -I "$DIST/include" -I "$kext_inc" \
        -I "$REPO/kernel" "$REPO/gpu/host/gpu-host.cpp" -o "$H/bin/gpu-host" \
        -L "$DIST/lib" -lreims_vgpu -lmediandk -lnativewindow -landroid -static-libstdc++ \
        -Wl,-rpath,'$ORIGIN/../lib:$ORIGIN'
    echo "built $H/bin/gpu-host"
}

build_record() {
    local H=$GPU_OUT/host
    local wire_inc=$DIST/include
    if [ -d "$RVG/crates/reims-vgpu-graphics/include" ]; then
        wire_inc=$RVG/crates/reims-vgpu-graphics/include
    fi
    mkdir -p "$H/bin"
    "$CC_aarch64_linux_android" -std=c11 -O2 -Wall -Wextra -Werror -I "$wire_inc" -I "$DIST/include" \
        "$REPO/gpu/record/record-device.c" \
        -o "$H/bin/record-device" -L "$DIST/lib" -lreims_vgpu -Wl,-rpath,'$ORIGIN/../lib'
    echo "built $H/bin/record-device"
}

[ $# -gt 0 ] || set -- lib bundle host
for part in "$@"; do
    case "$part" in
        lib) build_lib ;;
        bundle) build_bundle ;;
        host) build_host ;;
        record) build_record ;;
        *) echo "build-gpu.sh: no part '$part' (lib, bundle, host, record)" >&2; exit 2 ;;
    esac
done

