#!/bin/zsh
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

package="${0:a:h}/ResultSchema"
exec /usr/bin/xcrun swift test --package-path "$package" "$@"
