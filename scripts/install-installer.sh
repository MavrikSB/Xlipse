#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
. scripts/device.sh
B=build/guest-installer/idroid-installd
if [ ! -f "$B" ]; then
  echo "no app installer: scripts/build-installer.sh has not run" >&2
  exit 0
fi
dsh "mkdir -p $D/root/usr/libexec"
dput "$B" "$D/root/usr/libexec/idroid-installd"
if [ -f build/guest-installer/idroid-map-snapshot.dylib ]; then
  dput build/guest-installer/idroid-map-snapshot.dylib "$D/root/usr/libexec/idroid-map-snapshot.dylib"
fi
if [ -f build/guest-installer/idroid-airdrop.dylib ]; then
  dput build/guest-installer/idroid-airdrop.dylib "$D/root/usr/libexec/idroid-airdrop.dylib"
fi
if [ -f build/guest-installer/idroid-sensors.dylib ]; then
  dput build/guest-installer/idroid-sensors.dylib "$D/root/usr/libexec/idroid-sensors.dylib"
fi
