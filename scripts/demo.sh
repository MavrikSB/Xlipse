#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
IDROID_TARGET=app
export IDROID_TARGET
. scripts/device.sh
dkill
[ "$1" = stop ] && exit 0
adb install -r build/apk/idroid.apk >/dev/null
. scripts/device.sh
adb shell "device_config set_sync_disabled_for_tests persistent; \
  device_config put activity_manager max_phantom_processes 2147483647"
adb shell "settings put global settings_enable_monitor_phantom_procs false" >/dev/null 2>&1 || true
if ! dsh "[ -e $D/root/.system-volume ]"; then
  echo "copying the System volume into the app (once)..."
  adb shell "cd $STAGE && tar cf - --exclude root/private/var --exclude root/private/xarts root | $AS tar xf - -C $D"
  dsh "touch $D/root/.system-volume"
fi
if ! dsh "[ -e $D/root/private/var/.data-volume ]"; then
  echo "making the Data volume (once)..."
  dsh "rm -rf $D/root/private/var $D/root/private/xarts"
  COPYFILE_DISABLE=1 tar cf - -C work/rootfs/private var | adb exec-in $AS tar xf - -C $D/root/private
  dsh "touch $D/root/private/var/.data-volume"
fi
scripts/build-fwprep.sh host
rm -rf build/registry
build/host/fwprep registry -root build/registry work/fw/dt/d27ap.dtree
R=build/registry/System/Library/Caches/idroid
dsh "mkdir -p $D/root/System/Library/Caches/idroid"
for f in registry.bin registry.version DeviceTree; do dpush "$R/$f" "$D/root/System/Library/Caches/idroid/$f"; done
scripts/prepare-data.sh >/dev/null
scripts/install-audio.sh
dsh "touch $D/setup-by-script"
adb shell am start -n $PKG/.MainActivity >/dev/null
echo "The app is open and iOS is booting in it, up to the Home Screen (there is no lock screen)."
echo "Log: adb shell run-as $PKG cat files/ikernel.log"
