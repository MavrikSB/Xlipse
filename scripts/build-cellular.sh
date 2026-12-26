#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -eu
cd "$(dirname "$0")/.."
O=build/guest-cellular
mkdir -p "$O"
T="$O/idroid-cellular.new"
rm -f "$T"
trap 'rm -f "$T"' EXIT
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -Wall -fobjc-arc \
  -framework Foundation guest/cellular/idroid-cellular.m -o "$T"
codesign -f -s - --entitlements guest/cellular/entitlements.plist "$T"
mv "$T" "$O/idroid-cellular"
ls -l "$O/idroid-cellular"
