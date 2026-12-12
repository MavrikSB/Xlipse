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
bash "$P" wake sleep 1 swipe 0.5 0.995 0.5 0.35 0.2 sleep 2 key home sleep 1.5 > /dev/null 2>&1
if [ "${1:-home}" = settings ]; then
  bash "$P" tap 0.615 0.69 sleep 3 > /dev/null 2>&1
  SW='for i in 1 2 3 4; do input swipe 610 1900 610 800 500; input swipe 610 800 610 1900 500; done'
elif [ "${1:-home}" = flick ]; then
  SW='for i in 1 2 3 4; do input swipe 900 1328 300 1328 100; sleep 0.35; input swipe 300 1328 900 1328 100; sleep 0.35; done'
elif [ "${1:-home}" = ends ]; then
  SW='for i in 1 2 3; do input swipe 900 1328 300 1328 100; sleep 0.6; done; for i in 1 2 3 4; do input swipe 300 1328 900 1328 100; sleep 0.6; done'
else
  SW='for i in 1 2 3 4; do input swipe 1037 1328 183 1328 500; input swipe 183 1328 1037 1328 500; done'
fi
L=$(adb shell "dumpsys SurfaceFlinger --list | grep -a -o 'iDroid panel#[0-9]*' | head -1")
n0=$(dsh "grep -a -c 'frames:' $IOS_LOG")
adb shell "dumpsys SurfaceFlinger --latency-clear '$L'" > /dev/null
(adb shell "su -c '$SW'" > /dev/null 2>&1 &)
adb shell 'su -c "i=0; while [ \$i -lt 20 ]; do echo \$(cat /sys/kernel/gpu/gpu_clock 2>/dev/null || echo -) \$(cat /sys/kernel/gpu/gpu_busy 2>/dev/null || echo -); sleep 0.2; i=\$((i+1)); done"' | awk 'NF>=2{printf "%s/%s ", $1, $2} END{print ""}'
adb shell "dumpsys SurfaceFlinger --latency '$L'" > "$OUT/latency.txt"
dsh "grep -a 'frames:' $IOS_LOG | tail -n +$((n0+1)) | cut -c1-${WIDTH:-100}"
python3 - "$OUT/latency.txt" <<'PY'
import sys, statistics
rows=[l.split() for l in open(sys.argv[1]).read().splitlines()[1:] if len(l.split())==3]
t=sorted(int(r[1]) for r in rows if 0 < int(r[1]) < (1<<62))
if len(t) < 2: print("glass: no frames"); sys.exit()
gaps=[(b-a)/1e6 for a,b in zip(t,t[1:])]
run=[g for g in gaps if g < 100]
b={}
for g in run: b[round(g/8.333)]=b.get(round(g/8.333),0)+1
print(f"glass (last {len(t)} frames): median gap {statistics.median(run):.1f} ms, {1000*len(run)/sum(run):.0f}/s; gaps in refreshes of 8.3 ms:", ", ".join(f"{k}x:{v}" for k,v in sorted(b.items())))
PY
[ "${1:-home}" = settings ] && bash "$P" key home > /dev/null 2>&1
true
