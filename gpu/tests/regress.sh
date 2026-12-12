# SPDX-License-Identifier: GPL-3.0-or-later

host_start
mkdir -p s1
for t in foundation spawn fork xpcreply xpcburst workloops killed mementry portchurn; do
  for g in "" "--gpu $SOCKET"; do
    $IK --root $ROOT --scratch $T/s1 --panel-port 0 $g /usr/local/bin/$t > r.log 2>&1
    if grep -q '^done$' r.log; then echo "ok      $t ${g:+(gpu)}"; else echo "FAILED  $t ${g:+(gpu)}"; tail -3 r.log; fi
  done
done
$IK --root $ROOT --scratch $T/s1 --panel-port 0 /usr/local/bin/metaldev > r.log 2>&1; echo "metaldev without a GPU: exit $? ($(grep -h '^metaldev' r.log | tail -1))"
[ -f $T/device.igdv ] && $IK --root $ROOT --scratch $T/s1 --panel-port 0 --gpu-record $T/device.igdv /usr/local/bin/metaldev > r.log 2>&1; echo "metaldev with the record: exit $? ($(grep -h '^metaldev' r.log | head -1))"
host_stop
