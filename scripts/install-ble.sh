#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
out=build/ble
inbox=files/root/private/var/mobile/Media/iDroidInbox
job=ble-$(date +%s)
test -f "$out/ble.apk"
test "$(wc -c < "$out/key")" -eq 64
cmp "$out/key" "$out/Payload/BLE.app/key"
adb shell run-as dev.idroid.panel test -p "$inbox/.wake"
adb install -r "$out/ble.apk"
adb shell run-as dev.idroid.ble mkdir -p files
adb shell -T "run-as dev.idroid.ble sh -c 'umask 077; cat >files/key'" < "$out/key"
adb shell -T "run-as dev.idroid.panel sh -c 'umask 077; cat >files/ble.key && chmod 600 files/ble.key'" < "$out/key"
adb shell am start -n dev.idroid.ble/dev.idroid.panel.BleSetup
adb shell run-as dev.idroid.panel mkdir "$inbox/$job.part"
(cd "$out" && COPYFILE_DISABLE=1 tar cf - Payload) | adb exec-in run-as dev.idroid.panel tar xf - -C "$inbox/$job.part"
adb shell run-as dev.idroid.panel mv "$inbox/$job.part" "$inbox/$job"
adb shell "run-as dev.idroid.panel timeout 3 sh -c 'echo 1 > $inbox/.wake'"
