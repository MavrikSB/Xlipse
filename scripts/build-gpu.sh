#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later

set -eu
. "$(dirname "$0")/../gpu/env.sh"
DIST=$GPU_OUT/dist
T=aarch64-linux-android

build_lib() {
    gpu_check_m2v
    (cd "$RVG" &&
        export JEMALLOC_SYS_WITH_LG_PAGE=14 \
            AR="$NDK_BIN/llvm-ar" \
            NM="$NDK_BIN/llvm-nm" \
            RANLIB="$NDK_BIN/llvm-ranlib" &&
        cargo rustc --release --target $T -p reims-vgpu-c --lib --crate-type cdylib \
            --no-default-features -- -C link-arg=-Wl,-soname,libreims_vgpu.so &&
        cargo build --release --target $T -p reims-vgpu \
            --no-default-features --bin reims-vgpu-compile)
    rm -rf "$DIST/include/kext"
    mkdir -p "$DIST/lib" "$DIST/bin" "$DIST/include/kext"
    cp "$RVG/target/$T/release/libreims_vgpu_c.so" "$DIST/lib/libreims_vgpu.so"
    cp "$RVG/target/$T/release/reims-vgpu-compile" "$DIST/bin/"
    cp "$RVG/crates/reims-vgpu-c/include/reims_vgpu.h" "$DIST/include/"
    cp "$RVG/crates/reims-vgpu-graphics/include"/*.h "$DIST/include/"
    cp "$RVG/guest/kext/src"/*.hpp "$DIST/include/kext/"
    lib_notices "$DIST/LICENSES.txt"
    "$CC_aarch64_linux_android" -std=c11 -Wall -Wextra -Werror -pedantic -I "$DIST/include" \
        "$RVG/crates/reims-vgpu-c/tests/c/harness.c" -L "$DIST/lib" -lreims_vgpu \
        -Wl,-rpath,'$ORIGIN/../lib' -o "$DIST/bin/harness"
    echo "built $DIST"
}

lib_notices() {
    local out=$1 tmp=$1.tmp
    rm -f "$tmp"
    if ! (cd "$RVG" && python3 - "$T") > "$tmp" <<'PY'
import json
import pathlib
import subprocess
import sys

target = sys.argv[1]
proc = subprocess.run(
    [
        "cargo",
        "metadata",
        "--manifest-path",
        "Cargo.toml",
        "--filter-platform",
        target,
        "--format-version",
        "1",
    ],
    capture_output=True,
    text=True,
)
if proc.returncode != 0:
    sys.stderr.write(f"lib_notices: cargo metadata failed:\n{proc.stderr}")
    sys.exit(1)

meta = json.loads(proc.stdout)
packages = {pkg["id"]: pkg for pkg in meta["packages"]}
nodes = {node["id"]: node for node in meta["resolve"]["nodes"]}

root_ids = [pkg["id"] for pkg in meta["packages"] if pkg["name"] == "reims-vgpu-c"]
if len(root_ids) != 1:
    sys.stderr.write(f"lib_notices: expected 1 reims-vgpu-c package, found {len(root_ids)}\n")
    sys.exit(1)

reachable = {}
stack = [root_ids[0]]
while stack:
    pid = stack.pop()
    if pid in reachable:
        continue
    reachable[pid] = packages[pid]
    node = nodes.get(pid)
    if node:
        stack.extend(node.get("dependencies", []))

by_name = {}
for pkg in reachable.values():
    by_name.setdefault(pkg["name"], []).append(pkg)

def require_pkg(name):
    matches = by_name.get(name, [])
    if len(matches) != 1:
        sys.stderr.write(
            f"lib_notices: expected 1 resolved {name} package for {target}, found {len(matches)}\n"
        )
        sys.exit(1)
    return matches[0]

def read_notice(path):
    if not path.is_file():
        sys.stderr.write(f"lib_notices: missing license file {path}\n")
        sys.exit(1)
    text = path.read_text(encoding="utf-8").strip()
    if not text:
        sys.stderr.write(f"lib_notices: empty license file {path}\n")
        sys.exit(1)
    return text

jemalloc_sys = require_pkg("tikv-jemalloc-sys")
jemallocator = require_pkg("tikv-jemallocator")
sys_dir = pathlib.Path(jemalloc_sys["manifest_path"]).parent
alloc_dir = pathlib.Path(jemallocator["manifest_path"]).parent

sections = [
    (
        f"== jemalloc (tikv-jemalloc-sys {jemalloc_sys['version']})",
        read_notice(sys_dir / "jemalloc" / "COPYING"),
    ),
    (
        f"== tikv-jemalloc-sys {jemalloc_sys['version']}",
        read_notice(sys_dir / "LICENSE-MIT"),
    ),
    (
        f"== tikv-jemallocator {jemallocator['version']}",
        read_notice(alloc_dir / "LICENSE-MIT"),
    ),
]
sys.stdout.write("\n\n".join(f"{header}\n{body}" for header, body in sections) + "\n\n")
PY
    then
        rm -f "$tmp"
        return 1
    fi
    mv "$tmp" "$out"
}

bundle_shader() {
    local file=$1 source=$2 out=$OBJ/$3 symbol=$4
    sed -n '/^static NSString .*'"$source"' = @R"(/,/^)";/ { /^static NSString /d; /^)";/d; p; }' \
        "$SRC/src/$file.mm" > "$out.metal"
    test -s "$out.metal"
    xcrun -sdk iphoneos metal -mios-version-min="$MIN" -c "$out.metal" -o "$out.air"
    xcrun -sdk iphoneos metallib "$out.air" -o "$out.metallib"
    xxd -i -n "$symbol" "$out.metallib" | sed 's/^unsigned/static const unsigned/; /_len =/d' > "$out.inc"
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
    if xcrun -sdk iphoneos metal -v >/dev/null 2>&1; then
        bundle_shader RgfxRotatedSurface kRgfxRotateSource RgfxTurn rgfxTurn
        bundle_shader RgfxPvrtc kRgfxPvrtcSource RgfxPvrtc rgfxPvrtcShaders
        OBJC="$OBJC -DRGFX_EMBED_TURN -DRGFX_EMBED_PVRTC -I $OBJ"
    fi
    local CORE="RgfxObjectModel RgfxCaps RgfxRingWriter RgfxSerializer RgfxEncoder RgfxPassState RgfxPieces
      RgfxWireLayout RgfxRegion
      RgfxReplyReader RgfxLibraryKey RgfxCompletionThread RgfxFunctionConstants RgfxBinaryArchiveFile
      RgfxAirArguments RgfxKnownPipelines RgfxSlabs RgfxIcbSlotTable RgfxLibraryStream
      RgfxMetallibWriter RgfxGLLowering RgfxClMode RgfxLog RgfxFilePages RgfxMemoryShadow RgfxFiles
      RgfxVideoDriver RgfxVideoH264 RgfxVideoH265 RgfxMpsCaller RgfxGLCaller RgfxAngleCaller"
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
    local running=0 name src flags gl_digest
    gl_digest=$(cat "$SRC"/src/{RgfxGLLowering,RgfxMetallibWriter}.{cpp,hpp} | shasum -a 256 | cut -c1-32)
    for name in $CORE; do
        flags=
        if [ "$name" = RgfxGLLowering ]; then
            flags="-DRGFX_GL_LOWERING_DIGEST=\"$gl_digest\""
        fi
        compile "$SRC/src/$name.cpp" "$flags" >> "$OBJ/status.txt" &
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
    xcrun clang -arch arm64e -isysroot "$SDK" -miphoneos-version-min="$MIN" -Os -Wall -Wextra -Werror \
        -fobjc-arc -c "$REPO/gpu/bundle/clock_icon_ticks.m" -o "$OUT/clock-icon-ticks.o"
    xcrun clang++ -arch arm64e -isysroot "$SDK" -miphoneos-version-min="$MIN" -fobjc-arc \
        -Wl,-objc_stubs_small -bundle -undefined dynamic_lookup \
        -framework Metal -framework Foundation -framework IOKit -framework IOSurface \
        -F "$COMPAT" -framework IOGPU "$OBJ"/*.o "$OUT/clock-icon-ticks.o" -o "$B/reims-graphics"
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
    if [ ! -s "$DIST/LICENSES.txt" ]; then
        echo "build-gpu.sh: missing $DIST/LICENSES.txt (rebuild with scripts/build-gpu.sh lib)" >&2
        exit 1
    fi
    mkdir -p "$H/bin" "$H/lib"
    cp "$DIST/lib/libreims_vgpu.so" "$H/lib/"
    cp "$DIST/bin/reims-vgpu-compile" "$H/bin/"
    cp "$DIST/LICENSES.txt" "$H/LICENSES.txt"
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

logged() {
    local log=$1
    shift
    "$@" > "$log" 2>&1 || {
        tail -n 60 "$log"
        echo "build-gpu.sh: failed: $1 (the whole output: $log)" >&2
        return 1
    }
}

shim_notices() {
    echo "== libadrenotools"; cat "$GPU_SRC/libadrenotools/LICENSE"; echo
    echo "== linkernsbypass (libadrenotools)"; cat "$GPU_SRC/libadrenotools/lib/linkernsbypass/LICENSE"; echo
}

build_shim() {
    local D=$GPU_OUT/driver A=$GPU_OUT/adrenotools
    mkdir -p "$D"
    logged "$A-cmake.log" cmake -S "$GPU_SRC/libadrenotools" -B "$A" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29
    logged "$A-ninja.log" ninja -C "$A"
    for hook in main_hook hook_impl file_redirect_hook gsl_alloc_hook; do
        "$NDK_BIN/llvm-strip" -o "$D/lib$hook.so" "$A/src/hook/lib$hook.so"
    done
    "$CC_aarch64_linux_android" -std=c11 -O2 -Wall -Wextra -Werror -fPIC \
        -I "$GPU_SRC/libadrenotools/include" -c "$REPO/gpu/host/vulkan_shim.c" -o "$A/vulkan_shim.o"
    "$CC_aarch64_linux_android" -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers -fPIC \
        -c "$REPO/gpu/host/vulkan_adapt.c" -o "$A/vulkan_adapt.o"
    "$CXX_aarch64_linux_android" -shared -o "$A/libidroid_vulkan.so" "$A/vulkan_shim.o" "$A/vulkan_adapt.o" \
        -Wl,-soname,libvulkan.so.1 -Wl,--version-script,"$REPO/gpu/host/vulkan_shim.map" \
        -Wl,--exclude-libs,ALL "$A/libadrenotools.a" "$A/lib/linkernsbypass/liblinkernsbypass.a" \
        -landroid -ldl -llog -static-libstdc++
    "$NDK_BIN/llvm-strip" -o "$D/libidroid_vulkan.so" "$A/libidroid_vulkan.so"
    if [ ! -f "$D/libvulkan_freedreno.so" ] && [ ! -f "$D/libvulkan_panfrost.so" ]; then
        shim_notices > "$D/LICENSES.txt"
    fi
}

build_driver() {
    local D=$GPU_OUT/driver
    build_shim
    if [ -n "${TURNIP:-}" ]; then
        if [ ! -s "${TURNIP_NOTICES:-}" ]; then
            echo "TURNIP=$TURNIP needs TURNIP_NOTICES=FILE: its Mesa, and the copyright notices and terms of what is built into it" >&2
            exit 1
        fi
        cp "$TURNIP" "$D/libvulkan_freedreno.so"
    else
        build_turnip "$D"
    fi
    if [ "${PANVK:-}" = none ]; then
        rm -f "$D/libvulkan_panfrost.so"
    elif [ -n "${PANVK:-}" ]; then
        if [ ! -s "${PANVK_NOTICES:-}" ]; then
            echo "PANVK=$PANVK needs PANVK_NOTICES=FILE: its Mesa, and the copyright notices and terms of what is built into it" >&2
            exit 1
        fi
        cp "$PANVK" "$D/libvulkan_panfrost.so"
    else
        build_panvk "$D"
    fi
    {
        if [ -n "${TURNIP:-}" ]; then
            echo "== Turnip (libvulkan_freedreno.so), built elsewhere"
            cat "$TURNIP_NOTICES"; echo
        else
            echo "== Mesa $(cat "$GPU_SRC/mesa/VERSION" 2>/dev/null) (Turnip, libvulkan_freedreno.so)"
            cat "$GPU_SRC/mesa/docs/license.rst"; echo
            mesa_notices "$GPU_OUT/mesa/build" "$GPU_SRC/mesa/licenses" "$GPU_SRC/mesa"
        fi
        if [ "${PANVK:-}" = none ]; then
            :
        elif [ -n "${PANVK:-}" ]; then
            echo "== PanVK (libvulkan_panfrost.so), built elsewhere"
            cat "$PANVK_NOTICES"; echo
        else
            echo "== PanVK $(cat "$GPU_SRC/panvk/VERSION" 2>/dev/null) (libvulkan_panfrost.so, JimVulkan/mali-panvk)"
            cat "$GPU_SRC/panvk/android/NOTICE.txt"; echo
            mesa_notices "$GPU_SRC/panvk/build-android" "$GPU_SRC/panvk/LICENSES" "$GPU_SRC/panvk"
        fi
        shim_notices
    } > "$D/LICENSES.txt"
    echo "built $D"
}

mesa_notices() {
    local B=$1 L=$2 S=$3
    local files lic
    files=$( (cd "$B" && ninja -t deps) | awk '/^    /{print $1}' | sort -u | grep -v -e "^$NDK" -e '^/usr/')
    echo "-- The copyright notices of the sources built into it:"
    (cd "$B" && echo "$files" | xargs grep -h -i -E '^[[:space:]/*#;-]*copyright' 2>/dev/null) |
        sed -E 's/^[[:space:]/*#;-]*//; s/[[:space:]]+$//' | sort -u
    echo
    echo "-- The licenses they name:"
    (cd "$B" && echo "$files" | xargs grep -h -o -E 'SPDX-License-Identifier: *[A-Za-z0-9.+ ()-]+' 2>/dev/null) |
        sed -E 's/SPDX-License-Identifier: *//; s/[[:space:]]+$//' | sort | uniq -c | sort -rn
    echo
    for text in MIT Apache-2.0 GPL-2.0-only Linux-Syscall-Note; do
        case "$text" in
        Linux-Syscall-Note)
            lic="$L/exceptions/Linux-Syscall-Note"
            [ -f "$lic" ] || lic="$L/Linux-syscall-note.txt"
            ;;
        *)
            lic="$L/$text"
            [ -f "$lic" ] || lic="$L/$text.txt"
            ;;
        esac
        if [ ! -f "$lic" ]; then
            echo "mesa_notices: no $text license in $L" >&2
            exit 1
        fi
        echo "-- $text"; cat "$lic"; echo
    done
    echo "-- The terms of the sources that name no license but carry their own:"
    (cd "$B" && echo "$files" | python3 "$REPO/scripts/source-terms.py" "$S")
}

build_turnip() {
    local M=$GPU_OUT/mesa
    mkdir -p "$M"
    cat > "$M/cross.txt" <<CROSS
[binaries]
ar = '$NDK_BIN/llvm-ar'
c = ['$NDK_BIN/aarch64-linux-android33-clang']
cpp = ['$NDK_BIN/aarch64-linux-android33-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '--start-no-unused-arguments', '-static-libstdc++', '--end-no-unused-arguments']
c_ld = '$NDK_BIN/ld.lld'
cpp_ld = '$NDK_BIN/ld.lld'
strip = '$NDK_BIN/llvm-strip'
pkg-config = ['env', 'PKG_CONFIG_LIBDIR=$M/no-pkgconfig', 'pkg-config']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
CROSS
    [ -f "$M/build/build.ninja" ] || rm -rf "$M/build"
    [ -d "$M/build" ] || logged "$M/setup.log" meson setup "$M/build" "$GPU_SRC/mesa" \
        --cross-file "$M/cross.txt" -Dbuildtype=release -Db_ndebug=true -Dplatforms=android \
        -Dplatform-sdk-version=33 -Dandroid-stub=true -Dandroid-libbacktrace=disabled \
        -Dgallium-drivers= -Dvideo-codecs= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl \
        -Degl=disabled -Dzstd=disabled -Dandroid-strict=false
    logged "$M/configure.log" meson configure "$M/build" -Dandroid-strict=false
    logged "$M/ninja.log" ninja -C "$M/build" src/freedreno/vulkan/libvulkan_freedreno.so
    "$NDK_BIN/llvm-strip" -o "$1/libvulkan_freedreno.so" "$M/build/src/freedreno/vulkan/libvulkan_freedreno.so"
}

build_panvk() {
    local P=$GPU_SRC/panvk
    if [ ! -f "$P/build.sh" ]; then
        echo "build-gpu.sh: no $P/build.sh: run scripts/gpu-sources.sh panvk" >&2
        exit 1
    fi
    logged "$GPU_OUT/panvk-build.log" \
        env BUILD_DIR=build-android GRALLOC=1 sh "$P/build.sh" "$NDK"
    if [ ! -f "$P/build-android/libvulkan_panfrost.so" ]; then
        echo "build-gpu.sh: $P/build.sh finished without build-android/libvulkan_panfrost.so" >&2
        exit 1
    fi
    cp "$P/build-android/libvulkan_panfrost.so" "$1/libvulkan_panfrost.so"
}

[ $# -gt 0 ] || set -- lib bundle host
for part in "$@"; do
    case "$part" in
        lib) build_lib ;;
        bundle) build_bundle ;;
        host) build_host ;;
        record) build_record ;;
        driver) build_driver ;;
        shim) build_shim ;;
        *) echo "build-gpu.sh: no part '$part' (lib, bundle, host, record, driver, shim)" >&2; exit 2 ;;
    esac
done
