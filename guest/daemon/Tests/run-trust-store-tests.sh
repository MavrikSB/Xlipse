#!/bin/zsh
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

daemon="${0:a:h:h}"
temporary="$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/vphone-trust-store-tests.XXXXXX")"
trap '/bin/rm -rf "$temporary"' EXIT

compiler=("${SWIFTC:-swiftc}")
[[ -x /usr/bin/xcrun ]] && compiler=(/usr/bin/xcrun --sdk macosx swiftc)

flags=(-swift-version 6 -module-cache-path "$temporary/modules")

"${compiler[@]}" "${flags[@]}" -parse-as-library \
    "$daemon/Daemon/GuestMethodSpec.swift" \
    "$daemon/Daemon/GuestPaging.swift" \
    "$daemon/Daemon/GuestTrustStore.swift" \
    "$daemon/Daemon/GuestSecurityCADispatch.swift" \
    "$daemon/Tests/TrustStoreTests.swift" \
    -o "$temporary/trust-store-tests"

/usr/bin/openssl req -x509 -newkey rsa:2048 -keyout "$temporary/key.pem" -nodes -days 1 \
    -subj "/CN=Test CA" -outform DER -out "$temporary/cert.der" 2>/dev/null

"$temporary/trust-store-tests" "$temporary/cert.der"
