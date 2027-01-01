#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

cd "$(dirname "$0")/.." || exit 1
HOST=1
if [ "${1:-}" = --no-host ]; then HOST=0; shift; fi
TESTS="${*:-foundation installtxn spawn fork appfork xpcreply xpcburst manyports portsets surfacetiles bigdir volattr vfsconf pwritev openlock volfsopen punchrace preallocate setattrlist renamespelling clone mementry mainpanel panelpower workloops workloop_sync bootfixes vmreclaim fileport killed terminate killperm dirtytrack exitquiet exitlinger mincore persona auditsession settid issetugid isa portchurn devid deviceid workgroup remapshare vmcopy sendonce machnotify rwlock condtarget decoderthreads threadprobe semshare surfaceport network necpclaim kqclear kqproc kqexec fsevents kqwatch kqkill hidmotion motionattitude hidkeyboard hidmouse hidgamepad timebase itimer aio torch quickactions csreplace once credexec location remove shebang miscfault machfault syncfile machexc procfault bsdfault latemap sysctlfault fsfault threadfault kqfault sendfile sigstackfault sigfault faultstate evtonly acl}"
if [ -z "$*" ] && [ "${IDROID_TARGET:-shell}" != shell ]; then TESTS="$TESTS loopdgram"; fi
if [ -z "$*" ]; then TESTS="$TESTS micaccess"; fi
if [ -z "$*" ]; then TESTS="$TESTS taskdyld"; fi
if [ -z "$*" ]; then TESTS="$TESTS sigwait"; fi
if [ -z "$*" ]; then TESTS="$TESTS cpunumber"; fi
if [ -z "$*" ]; then TESTS="$TESTS clockrate"; fi
if [ -z "$*" ]; then TESTS="$TESTS spawncred"; fi
if [ -z "$*" ]; then TESTS="$TESTS spawnsetsid"; fi
if [ -z "$*" ]; then TESTS="$TESTS socknosigpipe"; fi
if [ -z "$*" ] && [ "${IDROID_TARGET:-shell}" != shell ]; then TESTS="$TESTS localpeer"; fi
if [ "${IDROID_PREPARE:-}" != skip ]; then
  for t in $TESTS; do
    case "$t" in hidkeyboard|hidmouse|hidgamepad) continue ;; esac
    IDROID_PREPARE=only scripts/run.sh || exit 1
    break
  done
fi
failed=0
for t in $TESTS; do
  if guest_out=$(IDROID_PREPARE=skip scripts/run.sh "/usr/local/bin/$t" 2>&1) &&
     printf '%s\n' "$guest_out" | grep -q '^done$'; then
    echo "ok      $t"
  else
    echo "FAILED  $t"
    failed=1
  fi
done
if [ -z "$*" ] && [ "$HOST" = 1 ]; then
  cr=$(printf '\r')
  if host_out=$(scripts/test-host.sh 2>/dev/null) &&
     printf '%s\n' "$host_out" | LC_ALL=C grep -Fxq -e done -e "done$cr"; then
    echo "ok      locktest (host)"
  else
    echo "FAILED  locktest (host)"
    failed=1
  fi
fi
exit $failed
