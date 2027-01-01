// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import IcliKit
import IcliSystem
import VphonedNative

extension GuestAPI {

    static func restoreSystemApps(_ ids: [String], respring restart: Bool) throws -> [String: Any] {
        let results = ids.map(restoreSystemApp)
        let changed = results.filter { $0["restored"] as? Bool == true }.count
        let failed = results.filter { $0["status"] as? String == "failed" }.count
        var result: [String: Any] = [
            "results": results,
            "restored": changed,
            "failed": failed,
            "respring": restart && changed > 0 ? respringResult() : NSNull(),
        ]
        guard failed == 0 else {
            result["error"] = "restore_incomplete"
            result["message"] = "\(failed) of \(ids.count) apps were not restored; see results"
            throw IcliError.commandFailed(result)
        }
        return result
    }

    static func restoreSystemApp(_ id: String) -> [String: Any] {
        var result: [String: Any] = ["bundle_id": id, "restored": false]
        do {
            try GuestSystemAppPolicy.validateBundleID(id)
            let directory = GuestSystemAppPolicy.backupDirectory(holding: id, exists: pathExists)
            guard let directory, pathExists(GuestSystemAppPolicy.manifestPath(id, in: directory)) else {
                if let record = try installedApp(id) {
                    result["status"] = "present"
                    result["bundle_path"] = record["bundle_path"] ?? ""
                    return result
                }
                throw GuestAPIError.notFound(
                    directory.map { "\(GuestSystemAppPolicy.backupContainerPath(id, in: $0)) has no manifest naming its original container" }
                        ?? "No backup of \(id) in \(GuestSystemAppPolicy.backupDirectories.joined(separator: " or "))",
                )
            }
            let backupPath = GuestSystemAppPolicy.backupContainerPath(id, in: directory)
            result["backup"] = backupPath
            result["legacy"] = GuestSystemAppPolicy.isLegacy(directory)
            let location = try readManifest(id, in: directory).location()
            result["container"] = location.containerPath
            result["app"] = location.appDirectoryName
            if let record = try installedApp(id) {
                result["status"] = "present"
                result["bundle_path"] = record["bundle_path"] ?? ""
                result["message"] = "\(id) is installed; the backup was left in place"
                return result
            }
            if pathExists(backupPath) {
                guard !pathExists(location.containerPath) else {
                    throw GuestAPIError.operationFailed("\(location.containerPath) already exists; the backup was left in place")
                }
                let moved = try moveBack(backupPath, to: location.containerPath)
                result["restore_method"] = moved.method
                if let warning = moved.warning {
                    result["warning"] = warning
                }
            } else {
                guard try bundleContainerExists(location) else {
                    throw GuestAPIError.notFound("The backup container \(backupPath) is missing")
                }
            }
            try checkBundleIdentifier(location, id)

            var method: UnsafeMutablePointer<CChar>?
            if let error = vp_ls_register_system_app(location.appPath, location.containerPath, &method) {
                defer { free(error) }
                throw GuestAPIError.operationFailed(
                    "\(String(cString: error)); the container is back at \(location.containerPath), "
                        + "run apps.restore_system again to retry the registration",
                )
            }
            defer { free(method) }
            let registration = try appRegistration(location.appPath)
            guard registration["registered"] as? Bool == true else {
                throw GuestAPIError.operationFailed("LaunchServices does not list \(location.appPath) after registration")
            }
            try? FileManager.default.removeItem(atPath: GuestSystemAppPolicy.manifestPath(id, in: directory))
            result["registration"] = method.map { String(cString: $0) } ?? ""
            result["status"] = "restored"
            result["restored"] = true
        } catch {
            result["status"] = "failed"
            result["error"] = describe(error)
        }
        return result
    }

    static func moveBack(_ source: String, to destination: String) throws -> (method: String, warning: String?) {
        var info = stat()
        guard lstat(source, &info) == 0, info.st_mode & mode_t(S_IFMT) == mode_t(S_IFDIR) else {
            throw GuestAPIError.operationFailed("\(source) is not a backup container directory")
        }
        if rename(source, destination) == 0 {
            return ("rename", nil)
        }
        let code = errno
        guard GuestSystemAppPolicy.restoreCopiesAcrossVolumes(renameErrno: code) else {
            throw GuestAPIError.operationFailed("Could not move \(source) back: \(String(cString: strerror(code)))")
        }
        let files = FileManager.default
        let staging = destination + ".partial"
        if pathExists(staging) {
            try files.removeItem(atPath: staging)
        }
        if let failure = preservingCopy(source, to: staging) {
            try? files.removeItem(atPath: staging)
            throw GuestAPIError.operationFailed("Could not copy \(source) back across volumes: \(failure)")
        }
        guard rename(staging, destination) == 0 else {
            let reason = String(cString: strerror(errno))
            try? files.removeItem(atPath: staging)
            throw GuestAPIError.operationFailed("Could not move the copy of \(source) into place: \(reason)")
        }
        do {
            try files.removeItem(atPath: source)
        } catch {
            return ("copy", "The container is back, but \(source) was not removed: \(describe(error))")
        }
        return ("copy", nil)
    }

    static func backedUpSystemAppIDs() -> [String] {
        let names = GuestSystemAppPolicy.backupDirectories.flatMap(directoryEntries)
        return Set(names.compactMap(GuestSystemAppPolicy.bundleID(forBackupEntry:))).sorted()
    }

    static func directoryEntries(_ directory: String) -> [String] {
        (try? FileManager.default.contentsOfDirectory(atPath: directory)) ?? []
    }

    static func removedSystemApps() throws -> [String: Any] {
        var backups: [[String: Any]] = []
        for directory in GuestSystemAppPolicy.backupDirectories {
            let ids = Set(directoryEntries(directory).compactMap(GuestSystemAppPolicy.bundleID(forBackupEntry:))).sorted()
            for id in ids {
                let backupPath = GuestSystemAppPolicy.backupContainerPath(id, in: directory)
                var entry: [String: Any] = [
                    "bundle_id": id,
                    "backup": pathExists(backupPath) ? backupPath : NSNull(),
                    "legacy": GuestSystemAppPolicy.isLegacy(directory),
                ]
                let current = try systemAppState(id)
                for key in ["registered", "installed", "placeholder", "bundle_path"] {
                    entry[key] = current[key]
                }
                do {
                    let manifest = try readManifest(id, in: directory)
                    let location = try manifest.location()
                    entry["container"] = location.containerPath
                    entry["container_uuid"] = location.containerUUID
                    entry["app"] = location.appDirectoryName
                    entry["removed_at"] = ISO8601DateFormatter().string(from: manifest.removedAt)
                    entry["restorable"] = pathExists(backupPath) || pathExists(location.containerPath)
                } catch {
                    entry["restorable"] = false
                    entry["error"] = describe(error)
                }
                backups.append(entry)
            }
        }
        func other(_ directory: String) -> [String] {
            directoryEntries(directory).filter { GuestSystemAppPolicy.bundleID(forBackupEntry: $0) == nil }.sorted()
        }
        return [
            "directory": GuestSystemAppPolicy.backupDirectory,
            "legacy_directory": GuestSystemAppPolicy.legacyBackupDirectory,
            "backups": backups,
            "other": other(GuestSystemAppPolicy.backupDirectory),
            "legacy_other": other(GuestSystemAppPolicy.legacyBackupDirectory),
        ]
    }

    static func readManifest(_ id: String, in directory: String) throws -> GuestSystemAppManifest {
        let path = GuestSystemAppPolicy.manifestPath(id, in: directory)
        var info = stat()
        guard lstat(path, &info) == 0, info.st_mode & mode_t(S_IFMT) == mode_t(S_IFREG), info.st_size <= 64 * 1024 else {
            throw GuestAPIError.operationFailed("\(path) is not a manifest file")
        }
        return try GuestSystemAppManifest.decode(Data(contentsOf: URL(fileURLWithPath: path)), expectedBundleID: id)
    }

    static func unregisterSystemApp(_ path: String, id: String) throws -> [String: Any] {
        var attempt = 1
        while true {
            var result: [String: Any] = [:]
            var failure: Error?
            do {
                if let error = vp_ls_unregister_system_app(id, path) {
                    defer { free(error) }
                    throw GuestAPIError.operationFailed(String(cString: error))
                }
                result = ["unregistered": true, "path": path]
            } catch {
                failure = error
            }
            let start = Date()
            polling: while true {
                let registered = try systemAppState(id)["registered"] as? Bool == true
                switch GuestAppUnregistration.next(registered: registered, attempt: attempt, waited: Date().timeIntervalSince(start)) {
                case .done:
                    if failure != nil || attempt > 1 {
                        result = ["unregistered": true, "path": path]
                    }
                    result["attempts"] = attempt
                    return result
                case .wait:
                    Thread.sleep(forTimeInterval: GuestAppUnregistration.pollInterval)
                case .retry:
                    attempt += 1
                    break polling
                case .fail:
                    let reason = failure.map(describe) ?? "LaunchServices still lists \(path) after unregistration"
                    throw GuestAPIError.operationFailed(
                        "\(reason) (unregistered \(attempt) times, still listed "
                            + "\(GuestAppUnregistration.settleTimeout) s after the last)",
                    )
                }
            }
        }
    }

    static func systemAppState(_ id: String) throws -> [String: Any] {
        guard let raw = vp_ls_system_app_state(id) else {
            throw GuestAPIError.operationFailed("Could not enumerate LaunchServices state for \(id)")
        }
        defer { free(raw) }
        guard let state = try JSONSerialization.jsonObject(with: Data(String(cString: raw).utf8)) as? [String: Any] else {
            throw GuestAPIError.operationFailed("Invalid LaunchServices state for \(id)")
        }
        return state
    }

    static func installedApp(_ id: String) throws -> [String: Any]? {
        let apps = try listApps()["apps"] as? [[String: Any]] ?? []
        return apps.first { $0["bundle_id"] as? String == id }
    }

    static func bundleContainerExists(_ location: GuestSystemAppLocation) throws -> Bool {
        var info = stat()
        guard lstat(location.containerPath, &info) == 0 else { return false }
        guard info.st_mode & mode_t(S_IFMT) == mode_t(S_IFDIR),
              let resolved = realpath(location.containerPath, nil)
        else {
            throw GuestAPIError.operationFailed("\(location.containerPath) is not a bundle container directory")
        }
        defer { free(resolved) }
        guard String(cString: resolved) == location.containerPath else {
            throw GuestAPIError.operationFailed("\(location.containerPath) resolves to \(String(cString: resolved))")
        }
        return true
    }

    static func checkBundleIdentifier(_ location: GuestSystemAppLocation, _ id: String) throws {
        var info = stat()
        guard lstat(location.appPath, &info) == 0, info.st_mode & mode_t(S_IFMT) == mode_t(S_IFDIR) else {
            throw GuestAPIError.operationFailed("\(location.appPath) is not an app bundle")
        }
        let plist = NSDictionary(contentsOfFile: location.appPath + "/Info.plist")
        guard let found = plist?["CFBundleIdentifier"] as? String else {
            throw GuestAPIError.operationFailed("\(location.appPath) has no readable Info.plist")
        }
        guard found == id else {
            throw GuestAPIError.operationFailed("\(location.appPath) is \(found), not \(id)")
        }
    }

    static func pathExists(_ path: String) -> Bool {
        var info = stat()
        return lstat(path, &info) == 0
    }

    static func respringResult() -> Any {
        do {
            return try respring()
        } catch {
            return ["error": describe(error)]
        }
    }

    static func describe(_ error: Error) -> String {
        switch error {
        case let error as IcliError: error.message
        case let error as GuestAPIError: error.description
        case let error as GuestSystemAppPolicyError: error.description
        default: (error as NSError).localizedDescription
        }
    }
}
