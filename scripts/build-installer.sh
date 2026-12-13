#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
O=build/guest-installer
mkdir -p "$O"
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -g -Wall -fobjc-arc \
  -framework Foundation guest/installer/idroid-installd.m -o "$O/idroid-installd"
rm -rf "$O/idroid-installd.dSYM"
codesign -f -s - --entitlements guest/installer/entitlements.plist "$O/idroid-installd" 2>/dev/null
ls -l "$O/idroid-installd"

xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -Wall \
  guest/installer/idroid-pkgclient.c -o "$O/idroid-pkgclient"
codesign -f -s - "$O/idroid-pkgclient" 2>/dev/null
ls -l "$O/idroid-pkgclient"

app="$O/clip/Payload/Clip.app"
mkdir -p "$app"
cp guest/clipboard/Info.plist "$app/"
xcrun -sdk iphoneos clang -arch arm64 -miphoneos-version-min=15.0 -O1 -Wall -fobjc-arc \
  -framework Foundation -framework UIKit guest/clipboard/main.m -o "$app/Clip"
codesign -f -s - "$app"
