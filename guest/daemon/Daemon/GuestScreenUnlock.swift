// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit
import notify
import VphonedNative

enum GuestScreenUnlock {
    private static let exclusive = NSLock()
    private static let pollInterval = 0.1
    private static let padDelay = 1.0

    static func unlock(passcode: String?, timeout: Double) throws -> [String: Any] {
        guard timeout.isFinite, (1 ... 60).contains(timeout) else {
            throw GuestAPIError.invalidRequest("timeout_ms must be 1000–60000")
        }
        exclusive.lock()
        defer { exclusive.unlock() }

        let deadline = DispatchTime.now() + timeout
        let before = startingState(until: deadline)

        if before.locked {
            let lock = try collectDeviceSnapshot()["lock"] as? [String: Any]
            let hasPasscode = lock?["passcode_enabled"] as? Bool ?? false
            if hasPasscode, passcode == nil {
                throw GuestAPIError.operationFailed("the device has a passcode; pass it as passcode")
            }
            try unlock(hasPasscode: hasPasscode, passcode: passcode, deadline: deadline)
        } else if before.screenOff {
            _ = vp_screen_undim()
        }

        guard wait(until: deadline, for: { !$0.screenOff }) else {
            throw GuestAPIError.operationFailed("the display did not turn on within \(Int(timeout)) s")
        }

        let after = state()
        return [
            "locked": after.locked,
            "screen_off": after.screenOff,
            "was_locked": before.locked,
            "was_screen_off": before.screenOff,
        ]
    }

    private static let undimWait = 0.5
    private static let sidePressInterval = 1.5
    private static let tapToWakeQueue = DispatchQueue(label: "vphoned.tap-to-wake", qos: .userInteractive)
    private nonisolated(unsafe) static var lastSidePress: DispatchTime?

    static func startTapToWake() {
        vp_tap_to_wake_start {
            GuestScreenUnlock.tapToWakeQueue.async { GuestScreenUnlock.wakeForTap() }
        }
    }

    @discardableResult
    static func wakeDisplay(timeout: Double = 2) -> Bool {
        guard state().screenOff else { return true }
        let deadline = DispatchTime.now() + timeout
        _ = vp_screen_undim()
        if wait(until: DispatchTime.now() + undimWait, for: { !$0.screenOff }) { return true }
        _ = try? pressButton("power")
        return wait(until: deadline, for: { !$0.screenOff })
    }

    private static func wakeForTap() {
        _ = vp_screen_undim()
        tapToWakeQueue.asyncAfter(deadline: .now() + undimWait) {
            guard state().screenOff else {
                NSLog("vphoned: tap to wake: SBSUndimScreen lit the screen")
                return
            }
            guard lastSidePress.map { DispatchTime.now() >= $0 + sidePressInterval } ?? true else { return }
            lastSidePress = DispatchTime.now()
            if (try? pressButton("power")) != nil {
                NSLog("vphoned: tap to wake: still dark after SBSUndimScreen, pressed the side button")
            } else {
                NSLog("vphoned: tap to wake: still dark after SBSUndimScreen, the side button press failed")
            }
        }
    }

    private static func unlock(hasPasscode: Bool, passcode: String?, deadline: DispatchTime) throws {
        if state().screenOff {
            _ = vp_screen_undim()
            _ = wait(until: min(DispatchTime.now() + 1, deadline), for: { !$0.screenOff })
        }

        if hasPasscode, let passcode {
            _ = try pressButton("home")
            try enter(passcode, deadline: deadline)
            guard wait(until: deadline, for: { !$0.locked }) else {
                throw GuestAPIError.operationFailed("the device is still locked; the passcode was not accepted")
            }
            return
        }

        while state().locked {
            guard DispatchTime.now() < deadline else {
                throw GuestAPIError.operationFailed("the Lock Screen did not dismiss in time")
            }
            _ = try pressButton("home")
            _ = wait(until: min(DispatchTime.now() + 0.6, deadline), for: { !$0.locked })
        }
    }

    private static func enter(_ passcode: String, deadline: DispatchTime) throws {
        Thread.sleep(forTimeInterval: padDelay)
        guard state().locked else { return }
        let digits = passcode.unicodeScalars.map { ("0" ... "9").contains($0) ? Int($0.value) - 0x30 : -1 }
        if digits.allSatisfy({ $0 >= 0 }) {
            for digit in digits {
                _ = try hidPress(page: 0x07, usage: digit == 0 ? 0x27 : 0x1D + digit)
                Thread.sleep(forTimeInterval: 0.06)
            }
        } else {
            _ = try typeText(passcode, delayMS: 60)
        }
        let submitted = min(DispatchTime.now() + 1, deadline)
        if wait(until: submitted, for: { !$0.locked }) {
            return
        }
        _ = try pressKey("return")
    }

    static var screenIsOff: Bool { state().screenOff }

    static var panelIsDark: Bool {
        guard screenIsOff else { return false }
        var token: Int32 = 0
        guard notify_register_check("com.vphone.folddisplay.panel-dark", &token) == 0 else { return true }
        defer { notify_cancel(token) }
        var value: UInt64 = 0
        return notify_get_state(token, &value) != 0 || value != 1
    }

    private struct State: Equatable {
        let locked: Bool
        let screenOff: Bool
    }

    private static func state() -> State {
        let state = lockState()
        return State(
            locked: state["locked"] as? Bool ?? false,
            screenOff: state["screen_off"] as? Bool ?? false,
        )
    }

    private static func startingState(until deadline: DispatchTime) -> State {
        while true {
            let now = state()
            if now.locked || now.screenOff {
                return now
            }
            if DispatchTime.now() >= deadline {
                return now
            }
            if springBoardStarted() {
                Thread.sleep(forTimeInterval: pollInterval)
                if state() == now {
                    return now
                }
                continue
            }
            Thread.sleep(forTimeInterval: pollInterval)
        }
    }

    private static func springBoardStarted() -> Bool {
        var token: Int32 = 0
        guard notify_register_check("com.apple.springboard.finishedstartup", &token) == 0 else { return true }
        defer { notify_cancel(token) }
        var value: UInt64 = 0
        return notify_get_state(token, &value) != 0 || value != 0
    }

    private static func wait(until deadline: DispatchTime, for condition: (State) -> Bool) -> Bool {
        while true {
            if condition(state()) {
                return true
            }
            guard DispatchTime.now() < deadline else { return false }
            Thread.sleep(forTimeInterval: pollInterval)
        }
    }
}
