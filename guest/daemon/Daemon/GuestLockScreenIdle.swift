// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit
import notify

enum GuestLockScreenIdle {
    private static let settingsPath = "/var/mobile/Library/UserConfigurationProfiles/EffectiveUserSettings.plist"
    private static let changedNotification = "com.apple.managedconfiguration.effectivesettingschanged"
    private static let domain = "com.apple.springboard"
    private static let key = "SBMinimumLockscreenIdleTime"
    private static let never = Int(Int32.max)
    private static let queue = DispatchQueue(label: "vphoned.lock-screen-idle", qos: .utility)
    private static let defaultDomain = "com.vphone.vphoned"
    private static let defaultAppliedKey = "AutoLockNeverDefaultApplied"
    private static let defaultAttempts = 30

    private final class DefaultState: @unchecked Sendable {
        var started = false
        var superseded = false
        var pendingWorkItem: DispatchWorkItem?
    }

    private static let defaultState = DefaultState()

    static func startOnStartup() {
        #if !os(tvOS) && !os(watchOS)
        guard GuestRuntimePlatform.isIOS else { return }
        let shouldStart = queue.sync { () -> Bool in
            guard !defaultState.started else { return false }
            defaultState.started = true
            applyOnQueue(reason: "startup")
            return true
        }
        guard shouldStart else { return }
        var token: Int32 = 0
        let status = notify_register_dispatch(changedNotification, &token, queue) { _ in
            applyOnQueue(reason: "settings changed")
        }
        if status != 0 {
            NSLog("vphoned: lock screen idle: cannot observe Auto-Lock changes (notify status %u)", status)
        }
        queue.sync {
            scheduleNeverDefaultOnQueue(attempt: 1, delay: nil)
        }
        #endif
    }

    private static func isDefaultApplied() -> Bool {
        let applied = CFPreferencesCopyValue(
            defaultAppliedKey as CFString,
            defaultDomain as CFString,
            "mobile" as CFString,
            kCFPreferencesAnyHost,
        )
        return (applied as? Bool) == true
    }

    private static func markDefaultAppliedOnQueue() {
        guard !isDefaultApplied() else { return }
        do {
            _ = try writePreference(domain: defaultDomain, key: defaultAppliedKey, value: .bool(true))
        } catch {
            NSLog(
                "vphoned: lock screen idle: cannot record %@: %@",
                defaultAppliedKey,
                String(describing: error),
            )
        }
    }

    private static func scheduleNeverDefaultOnQueue(attempt: Int, delay: DispatchTimeInterval?) {
        guard !defaultState.superseded else { return }
        defaultState.pendingWorkItem?.cancel()
        let item = DispatchWorkItem {
            applyNeverDefaultOnQueue(attempt: attempt)
        }
        defaultState.pendingWorkItem = item
        if let delay {
            queue.asyncAfter(deadline: .now() + delay, execute: item)
        } else {
            queue.async(execute: item)
        }
    }

    private static func applyNeverDefaultOnQueue(attempt: Int) {
        defaultState.pendingWorkItem = nil
        guard !defaultState.superseded, !isDefaultApplied() else { return }
        do {
            if (autoLockSeconds() ?? 0) < never {
                _ = try setAutoLockSecondsOnQueue(0)
                NSLog("vphoned: lock screen idle: Auto-Lock set to Never as the guest default")
            }
            _ = try writePreference(domain: defaultDomain, key: defaultAppliedKey, value: .bool(true))
        } catch {
            guard !defaultState.superseded else { return }
            guard attempt < defaultAttempts else {
                NSLog(
                    "vphoned: lock screen idle: Auto-Lock default not applied after %d attempts: %@",
                    attempt,
                    String(describing: error),
                )
                return
            }
            scheduleNeverDefaultOnQueue(attempt: attempt + 1, delay: .seconds(10))
        }
    }

    static func autoLockSeconds() -> Int? {
        guard let data = FileManager.default.contents(atPath: settingsPath),
              let plist = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any],
              let values = plist["restrictedValue"] as? [String: Any],
              let setting = values["maxInactivity"] as? [String: Any]
        else { return nil }
        return (setting["value"] as? NSNumber)?.intValue
    }

    static func lockScreenMinimum() -> Int? {
        let value = CFPreferencesCopyValue(
            key as CFString,
            domain as CFString,
            "mobile" as CFString,
            kCFPreferencesAnyHost,
        )
        return (value as? NSNumber)?.intValue
    }

    static func describe() -> [String: Any] {
        let autoLock = autoLockSeconds()
        let minimum = lockScreenMinimum()
        return [
            "auto_lock_seconds": autoLock.map { $0 as Any } ?? NSNull(),
            "never": autoLock.map { $0 >= never } ?? false,
            "lock_screen_minimum_seconds": minimum.map { $0 as Any } ?? NSNull(),
        ]
    }

    static func setAutoLockSeconds(_ seconds: Int) throws -> [String: Any] {
        guard seconds >= 0, seconds <= never else {
            throw IcliError.failed("Auto-Lock seconds must be between 0 and Int32.max")
        }
        return try queue.sync {
            let result = try setAutoLockSecondsOnQueue(seconds)
            defaultState.superseded = true
            defaultState.pendingWorkItem?.cancel()
            defaultState.pendingWorkItem = nil
            markDefaultAppliedOnQueue()
            return result
        }
    }

    private static func setAutoLockSecondsOnQueue(_ seconds: Int) throws -> [String: Any] {
        let target = seconds == 0 ? never : seconds
        try commitThroughProfiled(target)
        let deadline = DispatchTime.now() + .seconds(3)
        while autoLockSeconds() != target {
            guard DispatchTime.now() < deadline else {
                throw IcliError.failed("profiled did not apply the Auto-Lock change")
            }
            Thread.sleep(forTimeInterval: 0.1)
        }
        applyOnQueue(reason: "requested Auto-Lock \(seconds)s")
        var result = describe()
        result["requested_auto_lock_seconds"] = seconds
        return result
    }

    private static func commitThroughProfiled(_ target: Int) throws {
        guard dlopen("/System/Library/PrivateFrameworks/ManagedConfiguration.framework/ManagedConfiguration", RTLD_NOW) != nil else {
            throw IcliError.unavailable("ManagedConfiguration framework could not be loaded")
        }
        guard let cls = NSClassFromString("MCProfileConnection") as? NSObject.Type else {
            throw IcliError.unavailable("MCProfileConnection class is missing")
        }
        guard let conn = cls.perform(NSSelectorFromString("sharedConnection"))?.takeUnretainedValue() as? NSObject else {
            throw IcliError.unavailable("MCProfileConnection sharedConnection is unavailable")
        }
        let selector = NSSelectorFromString("setParametersForSettingsByType:toSystem:user:passcode:")
        guard conn.responds(to: selector) else {
            throw IcliError.unavailable("MCProfileConnection setParametersForSettingsByType is missing")
        }
        typealias Call = @convention(c) (AnyObject, Selector, NSDictionary, Bool, Bool, NSString?) -> Void
        let imp = unsafeBitCast(class_getMethodImplementation(type(of: conn), selector), to: Call.self)
        let params: NSDictionary = ["restrictedValue": ["maxInactivity": ["value": NSNumber(value: target), "rangeMinimum": NSNumber(value: 0)]]]
        imp(conn, selector, params, false, true, nil)
    }

    private static func applyOnQueue(reason: String) {
        guard let autoLock = autoLockSeconds() else {
            NSLog("vphoned: lock screen idle (%@): Auto-Lock is not readable, nothing changed", reason)
            return
        }
        let minimum = lockScreenMinimum()
        do {
            if autoLock >= never {
                guard minimum != never else { return }
                _ = try writePreference(domain: domain, key: key, value: .int(Int64(never)))
                NSLog("vphoned: lock screen idle (%@): Auto-Lock is Never, Lock Screen follows from the next SpringBoard start", reason)
            } else if minimum == never {
                _ = try deletePreference(domain: domain, key: key)
                NSLog("vphoned: lock screen idle (%@): Auto-Lock is %d s, Lock Screen is back to its own timeout", reason, autoLock)
            }
        } catch {
            NSLog("vphoned: lock screen idle (%@): %@", reason, String(describing: error))
        }
    }
}
