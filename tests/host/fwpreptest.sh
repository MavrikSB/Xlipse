#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later





set -e
cd "$(dirname "$0")/../../tools/fwprep"
if ! command -v go >/dev/null 2>&1; then
  echo "fwpreptest: no go, skipped"
  exit 0
fi
exec go test -run 'TestSyncWifiService|TestJobKeepsDNSWithInvalidWifiPreferences' -count=1 .
