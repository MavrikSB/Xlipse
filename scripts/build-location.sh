#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -eu
cd "$(dirname "$0")/.."
O=build/guest-location
mkdir -p "$O"
T="$O/idroid-location.new"
rm -f "$T"
trap 'rm -f "$T"' EXIT
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=27.0 -O1 -Wall -fobjc-arc \
  -framework Foundation -framework CoreLocation -framework ExternalAccessory guest/location/idroid-location.m -o "$T"
codesign -f -s - --entitlements guest/location/entitlements.plist "$T"
mv "$T" "$O/idroid-location"
ls -l "$O/idroid-location"
