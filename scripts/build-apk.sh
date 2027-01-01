#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
SDK="${ANDROID_HOME:-$HOME/dev/env/android-sdk}"
O=build/apk
if [ -z "$VERSION_NAME" ]; then
  VERSION_NAME="$(git describe --tags --match 'v[0-9]*' --dirty 2>/dev/null | sed 's/^v//')"
  [ -n "$VERSION_NAME" ] || { VERSION_NAME=0.0-unknown; echo "build-apk.sh: no git tag: version $VERSION_NAME"; }
fi
if [ -z "$VERSION_CODE" ]; then
  VERSION_CODE="$(git rev-list --count HEAD 2>/dev/null)" || VERSION_CODE=
  [ -n "$VERSION_CODE" ] || { VERSION_CODE=1; echo "build-apk.sh: no git history: version code 1"; }
fi
rm -rf "$O" && mkdir -p "$O/assets"
printf 'name=%s\ncode=%s\n' "$VERSION_NAME" "$VERSION_CODE" > "$O/version.properties"
mkdir -p "$O/lib/arm64-v8a"
NDK="${ANDROID_NDK:-$SDK/ndk/30.0.16248370}"
CC="$NDK/toolchains/llvm/prebuilt/$(ls "$NDK/toolchains/llvm/prebuilt" | head -1)/bin/aarch64-linux-android29-clang"
STRIP="$(dirname "$CC")/llvm-strip"
"$STRIP" --strip-debug -o "$O/lib/arm64-v8a/libikernel.so" build/android/ikernel
"$CC" -O2 -Wall -Wextra -shared -fPIC -o "$O/lib/arm64-v8a/libidroidpanel.so" app/jni/display.c app/jni/video.c \
  -landroid -lnativewindow -llog -ldl
"$CC" -O2 -Wall -Wextra -fPIE -pie -o "$O/lib/arm64-v8a/libidroidrelay.so" tools/display-relay.c
"$CC" -O2 -Wall -Wextra -fPIE -pie -o "$O/lib/arm64-v8a/libidroidkeygrab.so" app/jni/keygrab.c
if [ -f build/gpu/host/bin/gpu-host ] && { [ -d build/gpu/bundle/reims-graphics.bundle ] || [ -d build/gpu/bundle-mac/reims-graphics.bundle ]; }; then
  "$STRIP" -o "$O/lib/arm64-v8a/libgpuhost.so" build/gpu/host/bin/gpu-host
  "$STRIP" -o "$O/lib/arm64-v8a/libreims_vgpu.so" build/gpu/host/lib/libreims_vgpu.so
  "$STRIP" -o "$O/lib/arm64-v8a/libreims_vgpu_compile.so" build/gpu/host/bin/reims-vgpu-compile
  if [ -d build/gpu/bundle/reims-graphics.bundle ]; then
    mkdir -p "$O/assets/gpu"
    cp -R build/gpu/bundle/reims-graphics.bundle "$O/assets/gpu/"
    MACHO_BIN="$(dirname "$CC")"
    mkdir -p "$O/assets/gpu-vision"
    "$MACHO_BIN/clang" -target arm64e-apple-xros2.0 -ffreestanding -fvisibility=hidden -Os -Wall -Wextra -Werror \
        -c gpu/bundle/compat/vision-tiles.c -o "$O/vision-tiles.o"
    "$MACHO_BIN/ld64.lld" -arch arm64e -platform_version xros 2.0 2.0 -dylib -no_fixup_chains -adhoc_codesign \
        -undefined dynamic_lookup -install_name @loader_path/vision/tiles.dylib \
        "$O/vision-tiles.o" -o "$O/assets/gpu-vision/tiles.dylib"
  fi
  if [ -d build/gpu/bundle-watch/reims-graphics.bundle ]; then
    mkdir -p "$O/assets/gpu-watch"
    cp -R build/gpu/bundle-watch/reims-graphics.bundle "$O/assets/gpu-watch/"
  fi
  if [ -d build/gpu/bundle-mac/reims-graphics.bundle ]; then
    mkdir -p "$O/assets/gpu-mac"
    cp -R build/gpu/bundle-mac/reims-graphics.bundle "$O/assets/gpu-mac/"
  fi
  if [ -f build/gpu/driver/libidroid_vulkan.so ]; then
    cp build/gpu/driver/*.so "$O/lib/arm64-v8a/"
  else
    echo "build-apk.sh: no build/gpu/driver: no Vulkan adapter or bundled Mesa driver"
  fi
else
  echo "build-apk.sh: no build/gpu: the app will draw on the CPU, where that is chosen"
fi
if command -v go >/dev/null; then
  scripts/build-fwprep.sh android
  cp build/android/fwprep "$O/lib/arm64-v8a/libfwprep.so"
  MODS="$(go env GOMODCACHE)"
  mkdir -p "$O/assets"
  {
    echo "== Go $(go env GOVERSION)"
    go_lic=""
    for cand in "$(go env GOROOT)/LICENSE" /usr/share/licenses/golang/LICENSE /usr/share/doc/golang/copyright; do
      if [ -f "$cand" ]; then go_lic="$cand"; break; fi
    done
    if [ -n "$go_lic" ]; then cat "$go_lic"; else echo "(Go BSD-3-Clause license: https://go.dev/LICENSE)"; fi
    echo
    go version -m build/android/fwprep | awk '$1 == "dep" { print $2, $3 }' | while read -r mod ver; do
      dir="$MODS/$(echo "$mod" | sed 's/[A-Z]/!&/g' | tr 'A-Z' 'a-z')@$ver"
      lic="$(ls "$dir"/LICENSE* "$dir"/LICENCE* "$dir"/COPYING* "$dir"/UNLICENSE* 2>/dev/null | head -1)"
      echo "== $mod $ver"
      if [ -n "$lic" ]; then cat "$lic"; else echo "(no license file: https://pkg.go.dev/$mod@$ver)"; fi
      echo
    done
  } > "$O/assets/NOTICES.txt"
else
  echo "build-apk.sh: no Go: the app cannot prepare a downloaded firmware"
fi
if [ -f "$O/lib/arm64-v8a/libreims_vgpu.so" ]; then
  if [ ! -s build/gpu/host/LICENSES.txt ]; then
    echo "build-apk.sh: missing build/gpu/host/LICENSES.txt (rebuild with scripts/build-gpu.sh lib host)" >&2
    exit 1
  fi
  mkdir -p "$O/assets"
  cat build/gpu/host/LICENSES.txt >> "$O/assets/NOTICES.txt"
fi
if [ -f "$O/lib/arm64-v8a/libidroid_vulkan.so" ]; then
  mkdir -p "$O/assets"
  cat build/gpu/driver/LICENSES.txt >> "$O/assets/NOTICES.txt"
fi
if [ -f app/libs/LICENSES.txt ]; then
  mkdir -p "$O/assets"
  cat app/libs/LICENSES.txt >> "$O/assets/NOTICES.txt"
fi
mkdir -p "$O/assets"
{ echo "== Unicode Character Database"; cat kernel/gen/UNICODE-LICENSE.txt; echo; } >> "$O/assets/NOTICES.txt"
(cd "$O" && zip -q base.apk assets/NOTICES.txt)
if [ -f build/camera/ISP.mediacapture ]; then
  mkdir -p "$O/assets/camera"
  cp build/camera/ISP.mediacapture "$O/assets/camera/"
else
  echo "build-apk.sh: no build/camera/ISP.mediacapture: guest camera unavailable"
fi
if [ -f build/guest-airplay/H264H7.videoencoder ]; then
  mkdir -p "$O/assets/airplay"
  cp build/guest-airplay/H264H7.videoencoder "$O/assets/airplay/"
else
  echo "build-apk.sh: no build/guest-airplay: iOS cannot mirror its screen to an AirPlay receiver"
fi
if [ -f build/guest-audio/iDroidAudio.driver/iDroidAudio ]; then
  mkdir -p "$O/assets/audio"
  cp -R build/guest-audio/iDroidAudio.driver "$O/assets/audio/"
else
  echo "build-apk.sh: no build/guest-audio: iOS will have no sound device"
fi
if [ -f build/guest-gamepad/GamepadOutput.plugin/GamepadOutput ] &&
   [ -f build/guest-gamepad/GamepadOutput.plugin/Info.plist ]; then
  mkdir -p "$O/assets/gamepad"
  cp -R build/guest-gamepad/GamepadOutput.plugin "$O/assets/gamepad/"

else
  echo "build-apk.sh: no complete gamepad plug-in; run scripts/build-gamepad.sh for controller feedback"
fi
if [ -f build/guest-audio-mac/iDroidAudio.driver/Contents/MacOS/iDroidAudio ]; then
  mkdir -p "$O/assets/audio-mac"
  cp -R build/guest-audio-mac/iDroidAudio.driver "$O/assets/audio-mac/"
else
  echo "build-apk.sh: no build/guest-audio-mac: macOS will have no sound device"
fi
mkdir -p "$O/assets/daemons"
for daemon in build/guest-daemon/idroid-daemon \
              build/camera/idroid-camera-zoom.dylib \
              build/guest-installer/idroid-map-snapshot.dylib build/guest-installer/idroid-sensors.dylib \
              build/guest-installer/idroid-airdrop.dylib \
              build/guest-installer/idroid-status-bar.dylib; do
  if [ -f "$daemon" ]; then
    cp "$daemon" "$O/assets/daemons/"
  else
    echo "build-apk.sh: no $daemon"
  fi
done
if [ -f build/guest-daemon/idroid-daemon-tvos ]; then
  mkdir -p "$O/assets/daemons-tv"
  cp build/guest-daemon/idroid-daemon-tvos "$O/assets/daemons-tv/idroid-daemon"
else
  echo "build-apk.sh: no build/guest-daemon/idroid-daemon-tvos"
fi
for platform in ios tvos; do
  if [ -f "build/guest-hooks/$platform/launchdhook-idroid.dylib" ] &&
     [ -f "build/guest-hooks/$platform/SystemHook-idroid.dylib" ]; then
    mkdir -p "$O/assets/hooks-$platform"
    cp "build/guest-hooks/$platform/launchdhook-idroid.dylib" \
       "build/guest-hooks/$platform/SystemHook-idroid.dylib" "$O/assets/hooks-$platform/"
  else
    echo "build-apk.sh: no build/guest-hooks/$platform"
  fi
done
clock=build/guest-stopwatch
if [ -s "$clock/native-clock-phone/idroid-stopwatch.dylib" ] &&
   [ -s "$clock/native-clock-watch/idroid-stopwatch.dylib" ]; then
  for side in phone watch; do
    mkdir -p "$O/assets/native-clock-$side"
    cp "$clock/native-clock-$side/idroid-stopwatch.dylib" "$O/assets/native-clock-$side/"
  done
else
  echo "build-apk.sh: no complete stopwatch pair; run scripts/build-installer.sh for companion sync"
fi
mkdir -p "$O/assets/daemons-mac"
if [ -f build/guest-dns/idroid-dns-mac ]; then
  cp build/guest-dns/idroid-dns-mac "$O/assets/daemons-mac/idroid-dns"
else
  echo "build-apk.sh: no build/guest-dns/idroid-dns-mac"
fi
if [ -f build/guest-installer/idroid-mac-input ]; then
  cp build/guest-installer/idroid-mac-input "$O/assets/daemons-mac/"
else
  echo "build-apk.sh: no build/guest-installer/idroid-mac-input"
fi
if [ -f build/guest-location/idroid-location-mac ]; then
  cp build/guest-location/idroid-location-mac "$O/assets/daemons-mac/idroid-location"
else
  echo "build-apk.sh: no build/guest-location/idroid-location-mac"
fi
if [ -d build/guest-installer/share ]; then
  mkdir -p "$O/assets/share"
  cp -R build/guest-installer/share/Payload "$O/assets/share/"
fi
mkdir -p "$O/assets" && cp LICENSE "$O/assets/LICENSE"
if [ -e .git ] && revision=$(git describe --always --exclude='*' --abbrev=64 --dirty 2>/dev/null); then
  printf '%s\n' "$revision" > "$O/assets/revision.txt"
fi
KS=build/debug.keystore
[ -f "$KS" ] || keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias debug -keyalg RSA \
  -keysize 2048 -validity 10000 -dname "CN=iDroid debug" >/dev/null 2>&1
ANDROID_HOME="$SDK" ANDROID_SDK_ROOT="$SDK" ./gradlew :app:assembleRelease :app:hostClasses
APK=build/gradle/app/outputs/apk/release/app-release.apk
unzip -Z1 "$APK" > "$O/packed.txt"
MISSING="$(cd "$O" && find lib assets -type f ! -name .DS_Store | grep -vxF -f packed.txt || true)"
[ -z "$MISSING" ] || { echo "build-apk.sh: missing from the package:" $MISSING >&2; exit 1; }
AAPT2=
for cand in "$SDK"/build-tools/*/aapt2 "$SDK"/build-tools/*/aapt2.exe; do
  if [ -f "$cand" ]; then AAPT2="$cand"; fi
done
[ -n "$AAPT2" ] || { echo "build-apk.sh: no aapt2 in $SDK/build-tools" >&2; exit 1; }
"$AAPT2" dump xmltree --file AndroidManifest.xml "$APK" > "$O/manifest.txt"
if grep -E 'permission\.(BIND_ACCESSIBILITY_SERVICE|BIND_NOTIFICATION_LISTENER_SERVICE|READ_SMS|RECEIVE_SMS)"' "$O/manifest.txt" >&2; then
  echo "build-apk.sh: Play Protect blocks an APK that declares this" >&2
  exit 1
fi
DEXDUMP=
for cand in "$SDK"/build-tools/*/dexdump "$SDK"/build-tools/*/dexdump.exe; do
  if [ -f "$cand" ]; then DEXDUMP="$cand"; fi
done
unzip -q "$APK" 'classes*.dex' -d "$O/dex"
for dex in "$O"/dex/classes*.dex; do
  if [ -n "$DEXDUMP" ] && "$DEXDUMP" "$dex" | grep -qE "Class descriptor.*Landroid/(net/wifi/IWifiManager|bluetooth/IBluetoothManager|app/IActivityManager)"; then
    echo "build-apk.sh: compile-only hidden-api stub leaked into ${dex##*/}" >&2
    exit 1
  fi
done
cp "$APK" "$O/idroid.apk"
ls -l "$O/idroid.apk"
echo "build-apk.sh: version $VERSION_NAME ($VERSION_CODE)"
