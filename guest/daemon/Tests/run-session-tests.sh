#!/bin/zsh
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

daemon="${0:a:h:h}"
temporary="$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/vphone-session-tests.XXXXXX")"
trap '/bin/rm -rf "$temporary"' EXIT

/usr/bin/xcrun --sdk macosx clang -std=gnu11 -fobjc-arc -Wall -Wextra -Werror \
    -I "$daemon/Native" -I "$daemon/Native/Include" \
    -framework Foundation \
    "$daemon/Native/vphoned_proxy.c" \
    "$daemon/Native/vphoned_pty.c" \
    "$daemon/Native/vphoned_session.m" \
    "$daemon/Tests/SessionTests.m" \
    -o "$temporary/session-tests"

"$temporary/session-tests"
