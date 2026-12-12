#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
. scripts/device.sh
B=build/guest-audio/iDroidAudio.driver
if [ ! -f "$B/iDroidAudio" ]; then
  echo "no sound: scripts/build-audio.sh has not run" >&2
  exit 0
fi
H="$D/root/Library/Audio/Plug-Ins/HAL/iDroidAudio.driver"
dsh "mkdir -p '$H'"
dpush "$B/iDroidAudio" "$H/iDroidAudio"
dpush "$B/Info.plist" "$H/Info.plist"
