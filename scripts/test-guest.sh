#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

cd "$(dirname "$0")/.."
TESTS="${*:-foundation installtxn spawn fork appfork xpcreply xpcburst manyports portsets surfacetiles bigdir volattr pwritev setattrlist clone mementry mainpanel panelpower workloops workloop_sync bootfixes fileport killed exitquiet mincore persona settid isa portchurn devid workgroup remapshare vmcopy sendonce machnotify rwlock condtarget semshare surfaceport network kqclear hidmotion timebase itimer aio torch quickactions csreplace once location}"
if [ -z "$*" ] && [ "${IDROID_TARGET:-shell}" != shell ]; then TESTS="$TESTS loopdgram"; fi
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
