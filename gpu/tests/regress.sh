# SPDX-License-Identifier: GPL-3.0-or-later

host_start
failed=0
mkdir -p s1
for t in foundation spawn fork xpcreply xpcburst workloops killed mementry portchurn; do
  for g in "" "--gpu $SOCKET"; do
    $IK --root $ROOT --scratch $T/s1 --panel-port 0 $g /usr/local/bin/$t > r.log 2>&1
    if grep -q '^done$' r.log; then
      echo "ok      $t ${g:+(gpu)}"
    else
      echo "FAILED  $t ${g:+(gpu)}"
      tail -3 r.log
      failed=1
    fi
  done
done
metaldev() {
  expected=$1
  message=$2
  shift 2
  $IK --root $ROOT --scratch $T/s1 --panel-port 0 "$@" /usr/local/bin/metaldev > r.log 2>&1
  result=$?
  if [ "$result" = "$expected" ] && grep -Fxq "metaldev: $message" r.log; then
    echo "ok      metaldev ${*:-without a GPU} (exit $result)"
  else
    echo "FAILED  metaldev ${*:-without a GPU} (exit $result, expected $expected)"
    tail -5 r.log
    failed=1
  fi
}
metaldev 1 "no Metal device"
metaldev 0 done --gpu-record "$T/device.igdv"
host_stop
exit "$failed"
