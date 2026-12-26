#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later

HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../env.sh"
gpu_target
S=${1:-5}
WHOLE=$(mktemp) || exit 1
trap 'rm -f "$WHOLE" "$WHOLE.snap"' EXIT
adb shell "head -1 /proc/stat && sleep $S && head -1 /proc/stat" > "$WHOLE" &
phone_pid=$!
process_status=0
dsh "snap() { for p in \$(pidof ikernel libikernel.so) \$(pidof gpu-host libgpuhost.so); do
  cat /proc/\$p/stat 2>/dev/null || continue
  printf '\0' || return 1
done; return 0; }; snap && printf '====\0' && sleep $S && snap" > "$WHOLE.snap" || process_status=$?
wait "$phone_pid" || {
    status=$?
    echo "cpu.sh: whole-phone collection failed" >&2
    exit "$status"
}
if [ "$process_status" -ne 0 ]; then
    echo "cpu.sh: process collection failed" >&2
    exit "$process_status"
fi
python3 - "$WHOLE" "$WHOLE.snap" <<PY || exit $?
import sys,collections
def rows(snapshot):
    if not snapshot.endswith('\0'):
        raise ValueError('incomplete process snapshot')
    result = {}
    for record in snapshot.split('\0'):
        if not record: continue
        pid, rest = record.split(' (', 1)
        name, tail = rest.rsplit(') ', 1)
        fields = tail.split()
        result[int(pid), int(fields[19])] = (int(fields[11]) + int(fields[12]), name)
    return result
try:
    a,b=open(sys.argv[2]).read().split('====\0')
    A,B=rows(a),rows(b)
    if not A or not B:
        raise ValueError('empty process snapshot')
    t=[line.split() for line in open(sys.argv[1])]
    if len(t) != 2 or any(len(row) < 8 or row[0] != 'cpu' for row in t):
        raise ValueError('expected two whole-phone CPU samples')
    d=[int(y)-int(x) for x,y in zip(t[0][1:8],t[1][1:8])]
except (ValueError, IndexError) as error:
    sys.exit('cpu.sh: invalid CPU sample: %s' % error)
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
print('the whole phone: %.0f%% of one CPU'%((sum(d)-d[3]-d[4])/S))
PY
adb shell 'echo "cpu0 max $(($(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq)/1000)) of $(($(cat /sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq)/1000)) MHz, cpu6 max $(($(cat /sys/devices/system/cpu/cpu6/cpufreq/scaling_max_freq)/1000)) of $(($(cat /sys/devices/system/cpu/cpu6/cpufreq/cpuinfo_max_freq)/1000)) MHz; battery $(dumpsys battery | grep -aE "^[[:space:]]*temperature:" | tr -dc "0-9-") (tenths of a degree)"'
