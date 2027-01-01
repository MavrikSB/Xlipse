// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import IcliKit
import IcliSystem

extension GuestAPI {
    static func executeSetupAssistant(_ m: SetupAssistantMethod, _ params: [String: Any]) throws -> [String: Any] {
        switch m {
        case .setupStatus:
            try setupAssistantStatus()
        case .setupSkip:
            try skipSetupAssistant()
        }
    }

    private static let buddyDomain = "com.apple.purplebuddy"

    static let setupAssistantCurrentVersion = setupAssistantVersion(symbol: "BYBuddyIOSCurrentVersion")
    private static let tvSetupAssistantCurrentVersion = setupAssistantVersion(symbol: "BYBuddyTVOSCurrentVersion")
    private static let usesHomeViewSetupState = GuestSetupAssistantState.usesHomeViewPolicy(machine: GuestVirtualAudioProduct.machine())
    private static let usesTVSetupState = GuestSetupAssistantState.usesTVPolicy(machine: GuestVirtualAudioProduct.machine())

    private static func setupAssistantVersion(symbol name: String) -> Int? {
        let path = "/System/Library/PrivateFrameworks/SetupAssistant.framework/SetupAssistant"
        guard let handle = dlopen(path, RTLD_LAZY),
              let symbol = dlsym(handle, name)
        else { return nil }
        return Int(symbol.assumingMemoryBound(to: Int32.self).pointee)
    }

    private static func buddyValue(_ key: String) -> Any? {
        CFPreferencesCopyValue(key as CFString, buddyDomain as CFString, "mobile" as CFString, kCFPreferencesAnyHost)
    }

    private static var buddySetupVersion: Int? {
        (buddyValue("SetupVersion") as? NSNumber)?.intValue
    }

    private static var setupAssistantState: GuestSetupAssistantState {
        GuestSetupAssistantState(
            setupDone: buddyValue("SetupDone") as? Bool ?? false,
            version: usesHomeViewSetupState ? nil : usesTVSetupState ? (buddyValue("TVSetupVersion") as? NSNumber)?.intValue : buddySetupVersion,
            currentVersion: usesHomeViewSetupState ? nil : usesTVSetupState ? tvSetupAssistantCurrentVersion : setupAssistantCurrentVersion,
            requiresTVCompletion: usesTVSetupState,
            tvCompleted: usesTVSetupState && (buddyValue("TVBuddyCompletedSuccessfully") as? Bool == true),
            requiresHomeViewCompletion: usesHomeViewSetupState,
            forceNoBuddy: usesHomeViewSetupState && (buddyValue("ForceNoBuddy") as? Bool == true),
        )
    }

    private final class SetupAssistantMemo: @unchecked Sendable {
        let lock = NSLock()
        var completed = false
    }

    private static let setupAssistantMemo = SetupAssistantMemo()

    static func invalidateSetupAssistantCache() {
        setupAssistantMemo.lock.withLock { setupAssistantMemo.completed = false }
    }

    static func setupAssistantPending() -> Bool {
        if setupAssistantMemo.lock.withLock({ setupAssistantMemo.completed }) {
            return false
        }
        let pending = setupAssistantState.pending
        if !pending {
            setupAssistantMemo.lock.withLock { setupAssistantMemo.completed = true }
        }
        return pending
    }

    private static func setupAssistantStatus() throws -> [String: Any] {
        let processes = try listProcesses(filter: "Setup")["processes"] as? [[String: Any]] ?? []
        let pid = processes.first { $0["executable"] as? String == "/Applications/Setup.app/Setup" }?["pid"]
        let state = setupAssistantState
        if !state.pending {
            setupAssistantMemo.lock.withLock { setupAssistantMemo.completed = true }
        }
        return [
            "pending": state.pending,
            "running": pid != nil,
            "pid": pid ?? 0,
            "setup_done": state.setupDone,
            "setup_version": state.version.map { $0 as Any } ?? NSNull(),
            "current_version": state.currentVersion.map { $0 as Any } ?? NSNull(),
            "data_migration_done": dataMigrationDone().map { $0 as Any } ?? NSNull(),
        ]
    }

    static let systemBuildVersion: String? = {
        var size = 0
        guard sysctlbyname("kern.osversion", nil, &size, nil, 0) == 0, size > 0 else { return nil }
        var buffer = [CChar](repeating: 0, count: size)
        guard sysctlbyname("kern.osversion", &buffer, &size, nil, 0) == 0 else { return nil }
        let build = String(decoding: buffer.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
        return build.isEmpty ? nil : build
    }()

    static func dataMigrationDone() -> Bool? {
        func value(_ key: String) -> Any? {
            CFPreferencesCopyValue(
                key as CFString, GuestFirstBootSettle.migrationDomain as CFString,
                "mobile" as CFString, kCFPreferencesAnyHost,
            )
        }
        let results = value(GuestFirstBootSettle.migrationResultsKey) as? [String: Any]
        return GuestFirstBootSettle.dataMigrationDone(
            build: systemBuildVersion,
            lastSystemVersion: value(GuestFirstBootSettle.migrationLastSystemVersionKey) as? String,
            lastResultsBuild: results?["buildVersion"] as? String,
            migratorRunning: dataMigratorRunning(),
        )
    }

    private static func dataMigratorRunning() -> Bool {
        let processes = (try? listProcesses(filter: "com.apple.datami"))?["processes"] as? [[String: Any]] ?? []
        return processes.contains { ($0["executable"] as? String)?.hasSuffix(GuestFirstBootSettle.dataMigratorSuffix) == true }
    }

    private static func skipSetupAssistant() throws -> [String: Any] {
        guard let current = setupAssistantCurrentVersion else {
            throw GuestAPIError.unavailable("SetupAssistant.framework does not export BYBuddyIOSCurrentVersion")
        }
        let version = max(buddySetupVersion ?? 0, current)
        _ = try writePreference(domain: buddyDomain, key: "SetupDone", value: .bool(true))
        _ = try writePreference(domain: buddyDomain, key: "SetupFinishedAllSteps", value: .bool(true))
        _ = try writePreference(domain: buddyDomain, key: "SetupVersion", value: .int(Int64(version)))
        let springBoard: [String: Any]
        if dataMigrationDone() == false {
            springBoard = ["restarted": false, "reason": "data_migration_pending"]
        } else {
            do {
                springBoard = try respring()
            } catch let error as IcliError {
                throw IcliError.commandFailed([
                    "error": "springboard_restart_failed",
                    "message": "Setup Assistant's keys are written, but SpringBoard did not restart: \(error.message)",
                    "reason": "busy",
                    "retryable": true,
                ])
            }
        }
        var status = try setupAssistantStatus()
        status["respring"] = springBoard
        return status
    }
}
