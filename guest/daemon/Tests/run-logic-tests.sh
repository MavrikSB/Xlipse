#!/bin/zsh
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

daemon="${0:a:h:h}"
temporary="$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/vphone-logic-tests.XXXXXX")"
trap '/bin/rm -rf "$temporary"' EXIT

/usr/bin/xcrun --sdk macosx swiftc -swift-version 6 -emit-library -emit-module -module-name IcliKit \
    -module-cache-path "$temporary/module-cache" \
    "$daemon/Tests/IcliForegroundStub.swift" -o "$temporary/libIcliKit.dylib"

/usr/bin/xcrun --sdk macosx swiftc -swift-version 6 -parse-as-library \
    -module-cache-path "$temporary/module-cache" -I "$temporary" -L "$temporary" -lIcliKit \
    -Xlinker -rpath -Xlinker "$temporary" \
    "$daemon/Daemon/GuestServiceProfile.swift" \
    "$daemon/Daemon/GuestFirstBootSettle.swift" \
    "$daemon/Daemon/GuestDeviceNameRule.swift" \
    "$daemon/Daemon/GuestPointerScroll.swift" \
    "$daemon/Daemon/GuestBootstrapProgram.swift" \
    "$daemon/Daemon/GuestProcessSpawnPolicy.swift" \
    "$daemon/Daemon/GuestProcessOutput.swift" \
    "$daemon/Daemon/GuestProcessSpool.swift" \
    "$daemon/Daemon/Bootstrap/GuestBootstrapPlatform.swift" \
    "$daemon/Daemon/Bootstrap/GuestBootstrapRecord.swift" \
    "$daemon/Daemon/Bootstrap/GuestBootstrapAccounts.swift" \
    "$daemon/Daemon/GuestLoginShellRule.swift" \
    "$daemon/Daemon/GuestSetupAssistantState.swift" \
    "$daemon/Daemon/GuestHomeViewDistancePolicy.swift" \
    "$daemon/Daemon/GuestMobileGestaltAnswers.swift" \
    "$daemon/Daemon/GuestSettingsValue.swift" \
    "$daemon/Daemon/GuestMethodSpec.swift" \
    "$daemon/Daemon/GuestScreenshotSizing.swift" \
    "$daemon/Daemon/GuestPaging.swift" \
    "$daemon/Daemon/GuestAPI+Foreground.swift" \
    "$daemon/Daemon/GuestElementRequest.swift" \
    "$daemon/Daemon/GuestAccessibilityRequest.swift" \
    "$daemon/Tests/LogicTests.swift" \
    -o "$temporary/logic-tests"

"$temporary/logic-tests"
