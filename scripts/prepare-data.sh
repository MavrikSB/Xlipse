#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
. scripts/device.sh
if [ "${IDROID_TARGET:-shell}" = local ]; then
  scripts/build-fwprep.sh host
  mkdir -p "$DEV"
  dput build/host/fwprep "$DEV/fwprep"
  exec "$DEV/fwprep" data -root "$D/root" -ikernel "$IK" ${IDROID_LOCKSCREEN:+-lockscreen}
fi
scripts/build-fwprep.sh android
dsh "mkdir -p $DEV"
dput build/android/fwprep $DEV/fwprep
dsh "$DEV/fwprep data -root $D/root -ikernel $IK ${IDROID_LOCKSCREEN:+-lockscreen}"
