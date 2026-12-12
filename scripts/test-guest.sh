#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

cd "$(dirname "$0")/.."
TESTS="${*:-foundation spawn fork xpcreply xpcburst manyports portsets surfacetiles bigdir volattr pwritev setattrlist clone mementry mainpanel workloops workloop_sync bootfixes killed mincore persona settid isa portchurn devid workgroup remapshare vmcopy sendonce machnotify rwlock condtarget semshare surfaceport network hidmotion timebase}"
failed=0
for t in $TESTS; do
  if scripts/run.sh /usr/local/bin/$t 2>&1 | grep -q '^done$'; then
    echo "ok      $t"
  else
    echo "FAILED  $t"
    failed=1
  fi
done
if [ -z "$*" ]; then
  if scripts/test-host.sh 2>&1 | grep -q '^done$'; then echo "ok      locktest (host)"; else echo "FAILED  locktest (host)"; failed=1; fi
fi
exit $failed
