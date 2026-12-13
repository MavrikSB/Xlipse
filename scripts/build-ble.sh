#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
out=build/ble
src=guest/bluetooth
bt="$ANDROID_HOME/build-tools/36.0.0"
android="$ANDROID_HOME/platforms/android-36/android.jar"
mkdir -p "$out/classes" "$out/Payload/BLE.app"
xcrun -sdk iphoneos clang -arch arm64 -miphoneos-version-min=15.0 -fobjc-arc -fblocks -Os \
    "$src/main.m" -framework Foundation -framework UIKit -o "$out/Payload/BLE.app/BLE"
cp "$src/Info.plist" "$out/Payload/BLE.app/"
if [ ! -s "$out/key" ]; then
    (umask 077; openssl rand -hex 32 | tr -d '\n' > "$out/key")
fi
cp "$out/key" "$out/Payload/BLE.app/key"
codesign -f -s - "$out/Payload/BLE.app"
"$bt/aapt2" link --debug-mode -I "$android" --manifest "$src/android/AndroidManifest.xml" -o "$out/base.apk"
panel=app/src/dev/idroid/panel
javac --release 8 -cp "$android" -d "$out/classes" "$src"/android/*.java "$panel/BluetoothScan.java" "$panel/BluetoothReports.java" "$panel/Radio.java" "$panel/ClassicSdp.java" "$panel/Rfcomm.java" "$panel/Avdtp.java" "$panel/MediaSink.java" "$panel/GattLink.java" "$panel/AttRead.java" "$panel/AttWrite.java" "$panel/HciTransport.java" "$panel/UsbRadio.java" "$panel/UsbVoice.java" "$panel"/Accessory*.java "$panel"/Wifi*.java
jar cf "$out/bridge.jar" -C "$out/classes" .
"$bt/d8" --lib "$android" --min-api 31 --output "$out" "$out/bridge.jar"
NDK="${ANDROID_NDK:-$ANDROID_HOME/ndk/29.0.14206865}"
CC="$NDK/toolchains/llvm/prebuilt/$(ls "$NDK/toolchains/llvm/prebuilt" | head -1)/bin/aarch64-linux-android31-clang"
"$CC++" -std=c++20 -O2 -static -ffunction-sections -fdata-sections -Wl,--gc-sections \
  tools/accessory-route.cpp kernel/codesign.cpp -o "$out/accessory-route"
mkdir -p "$out/lib/arm64-v8a"
sh scripts/build-bluetooth-sbc.sh "$out" "$CC"
"$CC" -O2 -Wall -Wextra -shared -fPIC -Wl,-z,max-page-size=16384 -o "$out/lib/arm64-v8a/libidroidvoice.so" app/jni/usb_voice.c
jar uf "$out/base.apk" -C "$out" classes.dex -C "$out" lib/arm64-v8a/libidroidvoice.so
if [ ! -f "$out/debug.keystore" ]; then
    keytool -genkeypair -keystore "$out/debug.keystore" -storepass android -keypass android \
        -alias debug -keyalg RSA -validity 3650 -dname 'CN=iDroid BLE debug'
fi
"$bt/apksigner" sign --ks "$out/debug.keystore" --ks-pass pass:android --out "$out/ble.apk" "$out/base.apk"
