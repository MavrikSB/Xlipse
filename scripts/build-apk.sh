#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
SDK="${ANDROID_HOME:-$HOME/dev/env/android-sdk}"
BT="$SDK/build-tools/$(ls "$SDK/build-tools" | sort -V | tail -1)"
JAR="$SDK/platforms/android-37.0/android.jar"
[ -f "$JAR" ] || JAR="$SDK/platforms/android-37/android.jar"
[ -f "$JAR" ] || { echo "Install Android SDK Platform 37" >&2; exit 1; }
O=build/apk
if [ -z "$VERSION_NAME" ]; then
  VERSION_NAME="$(git describe --tags --match 'v[0-9]*' --dirty 2>/dev/null | sed 's/^v//')"
  [ -n "$VERSION_NAME" ] || { VERSION_NAME=0.0-unknown; echo "build-apk.sh: no git tag: version $VERSION_NAME"; }
fi
if [ -z "$VERSION_CODE" ]; then
  VERSION_CODE="$(git rev-list --count HEAD 2>/dev/null)"
  [ -n "$VERSION_CODE" ] || { VERSION_CODE=1; echo "build-apk.sh: no git history: version code 1"; }
fi



tool() {
  for cand in "$1" "$1.bat" "$1.exe"; do
    if [ -f "$cand" ]; then printf '%s\n' "$cand"; return 0; fi
  done
  echo "build-apk.sh: no $1" >&2
  return 1
}
D8="$(tool "$BT/d8")"
APKSIGNER="$(tool "$BT/apksigner")"

command -v zip >/dev/null || { echo "build-apk.sh: no zip: it packs the APK (install zip, or zip.exe on Windows)"; exit 1; }
rm -rf "$O" && mkdir -p "$O/classes" "$O/dex" "$O/gen"
appdir=app
set --
if [ "${IDROID_WINPLAY_VARIANT:-0}" = 1 ]; then
  appdir="$O/winplay"
  cp -R app "$appdir"
  package=dev.idroid.winplay
  java="$appdir/src/dev/idroid/panel"
  sed -i -e 's/android:label="iDroid"/android:label="iDroid WinPlay"/' \
    -e "s/dev\.idroid\.panel\.settings/$package.settings/g" \
    -e "s/dev\.idroid\.panel\.logs/$package.logs/g" "$appdir/AndroidManifest.xml"
  sed -i "s/dev\.idroid\.panel\.logs/$package.logs/g" "$java/LogProvider.java"
  sed -i 's/"dev.idroid.panel"/"dev.idroid.winplay"/g' "$java/AccessorySession.java"
  sed -i 's/PORT = 27042;/PORT = 27082;/' "$java/PanelLink.java"
  sed -i 's/override == null && port != PanelLink.PORT/override == null/' "$java/Kernel.java"
  sed -i 's/targetPackage="dev.idroid.panel"/targetPackage="dev.idroid.winplay"/g' "$appdir/res/xml/shortcuts.xml"
  set -- --rename-manifest-package "$package"
fi
"$BT/aapt2" compile --dir "$appdir/res" -o "$O/res.zip"
"$BT/aapt2" link --debug-mode -o "$O/base.apk" -I "$JAR" --manifest "$appdir/AndroidManifest.xml" --java "$O/gen" \
  --version-code "$VERSION_CODE" --version-name "$VERSION_NAME" "$@" "$O/res.zip"
javac --release 8 -Xlint:-options -cp "$JAR" -d "$O/classes" $(find "$appdir/src" "$O/gen" -name '*.java')

find "$O/classes" -name '*.class' > "$O/dex-args.txt"
"$D8" --lib "$JAR" --min-api 26 --output "$O/dex" "@$O/dex-args.txt"
(cd "$O/dex" && zip -q -j ../base.apk classes.dex)
mkdir -p "$O/lib/arm64-v8a"
cp build/android/ikernel "$O/lib/arm64-v8a/libikernel.so"
NDK="${ANDROID_NDK:-$SDK/ndk/29.0.14206865}"
CC="$NDK/toolchains/llvm/prebuilt/$(ls "$NDK/toolchains/llvm/prebuilt" | head -1)/bin/aarch64-linux-android29-clang"
"$CC" "$@" -O2 -Wall -Wextra -shared -fPIC -o "$O/lib/arm64-v8a/libidroidpanel.so" app/jni/display.c \
  -landroid -lnativewindow -llog -ldl
"$CC" "$@" -O2 -Wall -Wextra -fPIE -pie -o "$O/lib/arm64-v8a/libidroidrelay.so" tools/display-relay.c
"${CC}++" "$@" -std=c++17 -O3 -Wall -Wextra -shared -fPIC -static-libstdc++ -Wl,-z,max-page-size=16384 \
  -o "$O/lib/arm64-v8a/libidroidavc.so" app/jni/avc_service.cpp app/hw_avc.cpp -landroid -lmediandk -llog
sh scripts/build-bluetooth-sbc.sh "$O" "$CC"
"$CC" -O2 -Wall -Wextra -shared -fPIC -Wl,-z,max-page-size=16384 -o "$O/lib/arm64-v8a/libidroidvoice.so" app/jni/usb_voice.c
(cd "$O" && zip -q base.apk lib/arm64-v8a/libidroidavc.so lib/arm64-v8a/libidroidvoice.so lib/arm64-v8a/libikernel.so lib/arm64-v8a/libidroidpanel.so lib/arm64-v8a/libidroidrelay.so)
if [ -f build/gpu/host/bin/gpu-host ] && { [ -d build/gpu/bundle/reims-graphics.bundle ] || [ -d build/gpu/bundle-mac/reims-graphics.bundle ]; }; then
  STRIP="$(dirname "$CC")/llvm-strip"
  "$STRIP" -o "$O/lib/arm64-v8a/libgpuhost.so" build/gpu/host/bin/gpu-host
  "$STRIP" -o "$O/lib/arm64-v8a/libreims_vgpu.so" build/gpu/host/lib/libreims_vgpu.so
  "$STRIP" -o "$O/lib/arm64-v8a/libreims_vgpu_compile.so" build/gpu/host/bin/reims-vgpu-compile
  GPU_ASSETS=""
  if [ -d build/gpu/bundle/reims-graphics.bundle ]; then
    mkdir -p "$O/assets/gpu"
    cp -R build/gpu/bundle/reims-graphics.bundle "$O/assets/gpu/"
    GPU_ASSETS="$GPU_ASSETS assets/gpu"
  fi
  if [ -d build/gpu/bundle-watch/reims-graphics.bundle ]; then
    mkdir -p "$O/assets/gpu-watch"
    cp -R build/gpu/bundle-watch/reims-graphics.bundle "$O/assets/gpu-watch/"
    GPU_ASSETS="$GPU_ASSETS assets/gpu-watch"
  fi
  if [ -d build/gpu/bundle-mac/reims-graphics.bundle ]; then
    mkdir -p "$O/assets/gpu-mac"
    cp -R build/gpu/bundle-mac/reims-graphics.bundle "$O/assets/gpu-mac/"
    GPU_ASSETS="$GPU_ASSETS assets/gpu-mac"
  fi
  (cd "$O" && zip -q -r base.apk lib/arm64-v8a/libgpuhost.so lib/arm64-v8a/libreims_vgpu.so \
    lib/arm64-v8a/libreims_vgpu_compile.so $GPU_ASSETS)
else
  echo "build-apk.sh: no build/gpu: the app will draw on the CPU"
fi
if command -v go >/dev/null; then
  scripts/build-fwprep.sh android
  cp build/android/fwprep "$O/lib/arm64-v8a/libfwprep.so"
  (cd "$O" && zip -q base.apk lib/arm64-v8a/libfwprep.so)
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
  (cd "$O" && zip -q base.apk assets/NOTICES.txt)
else
  echo "build-apk.sh: no Go: the app cannot prepare a downloaded firmware"
fi
if [ -f build/camera/ISP.mediacapture ]; then
  mkdir -p "$O/assets/camera"
  cp build/camera/ISP.mediacapture "$O/assets/camera/"
  (cd "$O" && zip -q base.apk assets/camera/ISP.mediacapture)
else
  echo "build-apk.sh: no build/camera/ISP.mediacapture: guest camera unavailable"
fi
if [ -f build/guest-audio/iDroidAudio.driver/iDroidAudio ]; then
  mkdir -p "$O/assets/audio"
  cp -R build/guest-audio/iDroidAudio.driver "$O/assets/audio/"
  (cd "$O" && zip -q -r base.apk assets/audio)
else
  echo "build-apk.sh: no build/guest-audio: iOS will have no sound device"
fi
if [ -f build/guest-audio-mac/iDroidAudio.driver/Contents/MacOS/iDroidAudio ]; then
  mkdir -p "$O/assets/audio-mac"
  cp -R build/guest-audio-mac/iDroidAudio.driver "$O/assets/audio-mac/"
  (cd "$O" && zip -q -r base.apk assets/audio-mac)
else
  echo "build-apk.sh: no build/guest-audio-mac: macOS will have no sound device"
fi
mkdir -p "$O/assets/daemons"
for daemon in build/guest-installer/idroid-installd build/guest-installer/idroid-pkgclient build/guest-installer/idroid-map-snapshot.dylib \
              build/guest-installer/idroid-sensors.dylib build/guest-dns/idroid-dns build/guest-location/idroid-location; do
  if [ -f "$daemon" ]; then
    cp "$daemon" "$O/assets/daemons/"
  else
    echo "build-apk.sh: no $daemon"
  fi
done
(cd "$O" && zip -q -r base.apk assets/daemons)
if [ -f build/guest-dns/idroid-dns-mac ]; then
  mkdir -p "$O/assets/daemons-mac"
  cp build/guest-dns/idroid-dns-mac "$O/assets/daemons-mac/idroid-dns"
  (cd "$O" && zip -q -r base.apk assets/daemons-mac)
else
  echo "build-apk.sh: no build/guest-dns/idroid-dns-mac"
fi
if [ -d build/guest-installer/share ]; then
  mkdir -p "$O/assets/share"
  cp -R build/guest-installer/share/Payload "$O/assets/share/"
  (cd "$O" && zip -q -r base.apk assets/share)
fi
if [ -f build/guest-sileo/jb.tar.gz ]; then
  mkdir -p "$O/assets/sileo"
  cp build/guest-sileo/jb.tar.gz "$O/assets/sileo/jb.tar.gz"
  (cd "$O" && zip -q -0 base.apk assets/sileo/jb.tar.gz)
else
  echo "build-apk.sh: no build/guest-sileo/jb.tar.gz: Sileo and dpkg bootstrap unavailable"
fi
mkdir -p "$O/assets" && cp LICENSE "$O/assets/LICENSE"
(cd "$O" && zip -q base.apk assets/LICENSE)
"$BT/zipalign" -f 4 "$O/base.apk" "$O/aligned.apk"
KS=build/debug.keystore
[ -f "$KS" ] || keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias debug -keyalg RSA \
  -keysize 2048 -validity 10000 -dname "CN=iDroid debug" >/dev/null 2>&1
"$APKSIGNER" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android --out "$O/idroid.apk" "$O/aligned.apk"
ls -l "$O/idroid.apk"
echo "build-apk.sh: version $VERSION_NAME ($VERSION_CODE)"
