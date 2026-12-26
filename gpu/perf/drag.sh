#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later

HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../env.sh"
gpu_target
P=$REPO/scripts/panel.sh
OUT=$GPU_OUT
mkdir -p "$OUT"
if ! adb shell 'dumpsys activity activities | grep -a topResumedActivity' | grep -q 'dev.idroid.panel/'; then
  echo "drag.sh: the panel is not in front; nothing sent" >&2
  exit 1
fi
bash "$P" wake sleep 1 swipe 0.5 0.995 0.5 0.35 0.2 sleep 2 key home sleep 1.5 > /dev/null || exit $?
if [ "${1:-home}" = settings ]; then
  bash "$P" tap 0.615 0.69 sleep 3 > /dev/null || exit $?
  trap 'bash "$P" key home > /dev/null 2>&1' EXIT
  SW='for i in 1 2 3 4; do swipe 610 1900 610 800 500; swipe 610 800 610 1900 500; done'
elif [ "${1:-home}" = flick ]; then
  SW='for i in 1 2 3 4; do swipe 900 1328 300 1328 100; sleep 0.35; swipe 300 1328 900 1328 100; sleep 0.35; done'
elif [ "${1:-home}" = ends ]; then
  SW='for i in 1 2 3; do swipe 900 1328 300 1328 100; sleep 0.6; done; for i in 1 2 3 4; do swipe 300 1328 900 1328 100; sleep 0.6; done'
else
  SW='for i in 1 2 3 4; do swipe 1037 1328 183 1328 500; swipe 183 1328 1037 1328 500; done'
fi
swipe='swipe() {
  dumpsys window | grep -aF mCurrentFocus= | grep -qF " dev.idroid.panel/" || exit 1
  input swipe "$@" || exit 1
}'
L=$(adb shell "dumpsys SurfaceFlinger --list | grep -a -o 'iDroid panel#[0-9]*' | head -1")
[ -n "$L" ] || { echo "drag.sh: no panel layer" >&2; exit 1; }
n0=$(dsh "grep -a -c 'frames:' '$IOS_LOG' || [ \$? -eq 1 ]") || exit $?
adb shell "dumpsys SurfaceFlinger --latency-clear '$L'" >/dev/null || exit 1
adb shell 'su -c "i=0; while [ \$i -lt 20 ]; do echo \$(cat /sys/kernel/gpu/gpu_clock 2>/dev/null || echo -) \$(cat /sys/kernel/gpu/gpu_busy 2>/dev/null || echo -); sleep 0.2; i=\$((i+1)); done"' | awk 'NF>=2{printf "%s/%s ", $1, $2} END{print ""}' &
clocks=$!
adb shell "su -c '$swipe
  $SW'" >/dev/null &
drag=$!
status=0
{
  while kill -0 "$drag" 2>/dev/null; do
    adb shell "dumpsys SurfaceFlinger --latency '$L'" || status=1
    sleep 0.3
  done
  wait "$drag" || status=1
  sleep 0.05
  adb shell "dumpsys SurfaceFlinger --latency '$L'" || status=1
} > "$OUT/latency.txt"
wait "$clocks"
set -o pipefail
dsh "grep -a 'frames:' '$IOS_LOG' || [ \$? -eq 1 ]" |
  tail -n +$((n0+1)) | cut -c1-"${WIDTH:-100}" || status=$?
if [ "$status" = 0 ]; then python3 "$HERE/present.py" "$OUT/latency.txt" || status=$?; fi
exit "$status"
