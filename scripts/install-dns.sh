#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
. scripts/device.sh
B=build/guest-dns/idroid-dns
if [ ! -f "$B" ]; then
  echo "no DNS bridge: scripts/build-dns.sh has not run" >&2
  exit 0
fi
dsh "mkdir -p $D/root/usr/libexec"
dput "$B" "$D/root/usr/libexec/idroid-dns"
dsh "chmod 755 $D/root/usr/libexec/idroid-dns"
