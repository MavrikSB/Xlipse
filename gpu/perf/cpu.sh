#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later


HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../env.sh"
gpu_target
S=${1:-5}
WHOLE=$(mktemp)
adb shell "head -1 /proc/stat; sleep $S; head -1 /proc/stat" > "$WHOLE" &
dsh "snap() { for p in \$(pidof ikernel libikernel.so) \$(pidof gpu-host libgpuhost.so); do
  cat /proc/\$p/stat 2>/dev/null && printf '\0'
done; }; snap; printf '====\0'; sleep $S; snap" 2>/dev/null > "$WHOLE.snap"
wait
python3 - "$WHOLE" "$WHOLE.snap" <<PY
import sys,collections
a,b=open(sys.argv[2]).read().split('====\0')
m=open(sys.argv[1]).read()
def rows(snapshot):
    result = {}
    for record in snapshot.split('\0'):
        if not record: continue

        pid, rest = record.split(' (', 1)
        name, tail = rest.rsplit(') ', 1)
        fields = tail.split()
        result[pid] = (int(fields[11]) + int(fields[12]), name)
    return result
A,B=rows(a),rows(b)
S=$S
use=collections.Counter(); new=collections.Counter()
for p,(t,n) in B.items():
    if p in A: use[n]+=t-A[p][0]
    else: use[n]+=t; new[n]+=1
gone=collections.Counter(n for p,(t,n) in A.items() if p not in B)
tot=sum(use.values())
print('the system: %.0f%% of one CPU over %d s, %d processes'%(tot/S,S,len(B)))
for n,t in use.most_common(8):
    if t: print('  %4.0f%%  %s%s'%(t/S,n,' (%d started)'%new[n] if new[n] else ''))
if new: print('  started:',', '.join('%s x%d'%(n,k) for n,k in new.most_common(12)))
t=[l.split() for l in m.strip().splitlines()]
d=[int(y)-int(x) for x,y in zip(t[0][1:8],t[1][1:8])]
print('the whole phone: %.0f%% of one CPU'%((sum(d)-d[3]-d[4])/S))
PY
rm -f "$WHOLE" "$WHOLE.snap"
adb shell 'echo "cpu0 max $(($(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq)/1000)) of $(($(cat /sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq)/1000)) MHz, cpu6 max $(($(cat /sys/devices/system/cpu/cpu6/cpufreq/scaling_max_freq)/1000)) of $(($(cat /sys/devices/system/cpu/cpu6/cpufreq/cpuinfo_max_freq)/1000)) MHz; battery $(dumpsys battery | grep -aE "^[[:space:]]*temperature:" | tr -dc "0-9-") (tenths of a degree)"'
