#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
. scripts/device.sh
island_arg=""
case "${IDROID_ISLAND_FILL:-}" in
  1|yes) island_arg="-island-fill yes" ;;
  keep)  island_arg="-island-fill keep" ;;
  no)    island_arg="-island-fill no" ;;
esac
if [ "${IDROID_TARGET:-shell}" = local ]; then
  scripts/build-fwprep.sh host
  mkdir -p "$DEV"
  dput build/host/fwprep "$DEV/fwprep"
  exec "$DEV/fwprep" data -root "$D/root" -ikernel "$IK" ${IDROID_LOCKSCREEN:+-lockscreen} $island_arg
fi
scripts/build-fwprep.sh android
dsh "mkdir -p $DEV"
dput build/android/fwprep $DEV/fwprep
dsh "$DEV/fwprep data -root $D/root -ikernel $IK ${IDROID_LOCKSCREEN:+-lockscreen} $island_arg"
