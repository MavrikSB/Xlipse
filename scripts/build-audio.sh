#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
O=build/guest-audio/iDroidAudio.driver
rm -rf "$O" && mkdir -p "$O"
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -g -Wall -Wno-unused-parameter -bundle \
  -framework CoreFoundation -framework CoreAudio -lobjc guest/audio/idroid_audio.c -o "$O/iDroidAudio"
rm -rf "$O/iDroidAudio.dSYM"
codesign -f -s - "$O/iDroidAudio" 2>/dev/null
cp guest/audio/Info.plist "$O/Info.plist"
ls -l "$O"

M=build/guest-audio-mac/iDroidAudio.driver
rm -rf "$M" && mkdir -p "$M/Contents/MacOS"
xcrun -sdk macosx clang -arch arm64e -mmacosx-version-min=15.0 -O1 -g -Wall -Wno-unused-parameter -bundle \
  -framework CoreFoundation -framework CoreAudio guest/audio/idroid_audio.c -o "$M/Contents/MacOS/iDroidAudio"
rm -rf "$M/Contents/MacOS/iDroidAudio.dSYM"
codesign -f -s - "$M/Contents/MacOS/iDroidAudio" 2>/dev/null
cp guest/audio/Info-mac.plist "$M/Contents/Info.plist"
ls -l "$M/Contents/MacOS"
