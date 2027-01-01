// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import IcliKit
import IcliSystem
import VphonedNative

extension GuestAPI {
    static func executeSystemApps(_ m: SystemAppsMethod, _ params: [String: Any]) throws -> [String: Any] {
        switch m {
        case .otaAppsStatus:
            return try updateOTASystemApps(apply: false, removedIDs: systemAppIDs(params, key: "removed_bundle_ids"))
        case .otaAppsApply:
            return try updateOTASystemApps(apply: true, removedIDs: systemAppIDs(params, key: "removed_bundle_ids"))
        case .appsRemoveSystem:
            return try removeSystemApps(
                systemAppsToRemove(params),
                backup: bool(params, "backup", default: true),
                respring: bool(params, "respring", default: true),
            )
        case .appsRestoreSystem:
            let ids = try systemAppIDs(params) ?? backedUpSystemAppIDs()
            return try restoreSystemApps(ids, respring: bool(params, "respring", default: true))
        case .appsRemovedSystem:
            return try removedSystemApps()
        }
    }

    static let otaAppsLock = NSLock()

    static func updateOTASystemApps(apply: Bool, removedIDs: [String]?) throws -> [String: Any] {
        otaAppsLock.lock()
        defer { otaAppsLock.unlock() }
        let fm = FileManager.default
        let root = "/usr/local/share/vphone-ota"
        let build = "24A446"
        guard let data = fm.contents(atPath: root + "/Upgrade.plist"),
              let metadata = try PropertyListSerialization.propertyList(from: data, format: nil) as? [String: String],
              metadata["Build"] == systemBuildVersion, metadata["Build"] == build else {
            throw GuestAPIError.notFound("No matching installed OTA system-app payload.")
        }
        let backups = try removedSystemApps()["backups"] as? [[String: Any]] ?? []
        let inferred = backups.filter { $0["installed"] as? Bool == false }.compactMap { $0["bundle_id"] as? String }
        let removed = removedIDs ?? inferred
        for id in removed {
            try GuestSystemAppPolicy.validateBundleID(id)
            guard backups.contains(where: { $0["bundle_id"] as? String == id && $0["restorable"] as? Bool == true && $0["error"] == nil }) else {
                throw GuestAPIError.notFound("No valid removal backup for \(id); refusing OTA reconciliation.")
            }
        }
        if apply, !removed.isEmpty {
            _ = try removeSystemApps(removed, backup: false, respring: false)
        }
        let removedPending = try removed.filter { try systemAppState($0)["registered"] as? Bool == true }
        let apps = try listApps()["apps"] as? [[String: Any]] ?? []
        let installed = Dictionary(apps.compactMap { app in (app["bundle_id"] as? String).map { ($0, app) } },
                                   uniquingKeysWith: { first, _ in first })
        func executableName(_ info: [String: Any]) -> String? {
            guard let name = info["CFBundleExecutable"] as? String,
                  !name.isEmpty, !name.contains("/"), name != ".", name != ".." else { return nil }
            return name
        }
        var rows: [[String: Any]] = []
        for name in try fm.contentsOfDirectory(atPath: root + "/apps").sorted() where name.hasSuffix(".app") {
            let source = root + "/apps/" + name
            guard let info = NSDictionary(contentsOfFile: source + "/Info.plist") as? [String: Any],
                  let id = info["CFBundleIdentifier"] as? String else {
                throw GuestAPIError.operationFailed("Invalid staged Apple app: \(name)")
            }
            try GuestSystemAppPolicy.validateBundleID(id)
            if removed.contains(id) { continue }
            guard let bundlePath = installed[id]?["bundle_path"] as? String,
                  let location = try? GuestSystemAppLocation(bundlePath: bundlePath) else { continue }
            guard location.appDirectoryName == name, try bundleContainerExists(location) else {
                throw GuestAPIError.operationFailed("Staged Apple app does not match its installed container: \(id)")
            }
            try checkBundleIdentifier(location, id)
            guard let executable = executableName(info) else {
                throw GuestAPIError.operationFailed("Invalid staged Apple executable: \(id)")
            }
            guard let liveInfo = NSDictionary(contentsOfFile: location.appPath + "/Info.plist") as? [String: Any],
                  let liveExecutable = executableName(liveInfo) else {
                throw GuestAPIError.operationFailed("Invalid installed Apple executable: \(id)")
            }
            let matches = try NSDictionary(dictionary: liveInfo).isEqual(to: info)
                && Data(contentsOf: URL(fileURLWithPath: source + "/" + executable), options: .mappedIfSafe)
                == Data(contentsOf: URL(fileURLWithPath: location.appPath + "/" + liveExecutable), options: .mappedIfSafe)
            var row: [String: Any] = ["bundle_id": id, "path": location.appPath, "current": matches]
            if apply {
                let stage = location.containerPath + "/.ota-" + build + "-" + name
                if !matches {
                    if pathExists(stage) {
                        throw GuestAPIError.operationFailed("OTA app staging remains at \(stage); inspect or roll back before retrying.")
                    }
                    let attributes = try fm.attributesOfItem(atPath: location.appPath)
                    guard let owner = attributes[.ownerAccountID] as? NSNumber,
                          let group = attributes[.groupOwnerAccountID] as? NSNumber else {
                        throw GuestAPIError.operationFailed("Cannot read installed Apple app ownership.")
                    }
                    if let error = preservingCopy(source, to: stage) {
                        throw GuestAPIError.operationFailed("Cannot stage \(id): \(error)")
                    }
                    let stagedURL = URL(fileURLWithPath: stage)
                    let entries = fm.enumerator(at: stagedURL, includingPropertiesForKeys: nil)
                    guard lchown(stage, owner.uint32Value, group.uint32Value) == 0 else {
                        throw GuestAPIError.operationFailed("Cannot preserve Apple app ownership.")
                    }
                    while let url = entries?.nextObject() as? URL {
                        guard lchown(url.path, owner.uint32Value, group.uint32Value) == 0 else {
                            throw GuestAPIError.operationFailed("Cannot preserve ownership of \(url.path)")
                        }
                    }
                    _ = try killApp(id, force: true)
                    guard renameatx_np(AT_FDCWD, stage, AT_FDCWD, location.appPath, UInt32(RENAME_SWAP)) == 0 else {
                        throw GuestAPIError.operationFailed("Cannot publish target Apple app: \(String(cString: strerror(errno)))")
                    }
                    row["old_program"] = stage
                }
                let placeholder = location.containerPath + "/SerializedPlaceholder.ipa"
                let oldPlaceholder = location.containerPath + "/.ota-" + build + "-SerializedPlaceholder.ipa"
                var changed = !matches
                if pathExists(placeholder), !pathExists(oldPlaceholder) {
                    guard rename(placeholder, oldPlaceholder) == 0 else {
                        throw GuestAPIError.operationFailed("Could not quarantine the old serialized placeholder for \(id).")
                    }
                    changed = true
                }
                func registered() throws -> Bool {
                    try appRegistration(location.appPath)["registered"] as? Bool == true
                }
                if try changed || !registered() {
                    var method: UnsafeMutablePointer<CChar>?
                    if let error = vp_ls_register_system_app(location.appPath, location.containerPath, &method) {
                        defer { free(error) }
                        throw GuestAPIError.operationFailed(String(cString: error))
                    }
                    free(method)
                    guard try registered() else {
                        throw GuestAPIError.operationFailed("Updated Apple app is not registered: \(id)")
                    }
                }
                row["current"] = true
            }
            rows.append(row)
        }
        return ["build": build, "apps": rows, "pending": rows.filter { $0["current"] as? Bool != true }.count,
                "removed_bundle_ids": removed, "removed_pending": removedPending]
    }

    static func systemAppsToRemove(_ params: [String: Any]) throws -> [String] {
        guard let ids = try systemAppIDs(params) else {
            throw GuestAPIError.invalidRequest("bundle_ids must list the apps to remove", hint: "Pass bundle_ids as a non-empty array of bundle identifier strings")
        }
        return ids
    }

    static func systemAppIDs(_ params: [String: Any], key: String = "bundle_ids") throws -> [String]? {
        guard let value = params[key] else { return nil }
        guard let ids = value as? [String], (key == "removed_bundle_ids" || !ids.isEmpty), ids.allSatisfy({ !$0.isEmpty }) else {
            throw GuestAPIError.invalidRequest("\(key) must list bundle identifiers", hint: "Pass an array of non-empty bundle identifier strings")
        }
        var seen = Set<String>()
        return ids.filter { seen.insert($0).inserted }
    }

    static func removeSystemApps(_ ids: [String], backup: Bool, respring restart: Bool) throws -> [String: Any] {
        let results = ids.map { removeSystemApp($0, backup: backup) }
        let changed = results.filter { $0["removed"] as? Bool == true }.count
        let failed = results.filter { $0["status"] as? String == "failed" }.count
        var result: [String: Any] = [
            "results": results,
            "removed": changed,
            "failed": failed,
            "backup_directory": backup ? GuestSystemAppPolicy.backupDirectory : NSNull(),
            "respring": restart && changed > 0 ? respringResult() : NSNull(),
        ]
        guard failed == 0 else {
            result["error"] = "remove_incomplete"
            result["message"] = "\(failed) of \(ids.count) apps were not removed; see results"
            throw IcliError.commandFailed(result)
        }
        return result
    }

    static func removeSystemApp(_ id: String, backup: Bool) -> [String: Any] {
        var result: [String: Any] = ["bundle_id": id, "removed": false]
        do {
            try GuestSystemAppPolicy.validateBundleID(id)
            let record = try systemAppState(id)
            guard record["registered"] as? Bool == true else {
                return try finishInterruptedRemoval(id, result: result)
            }
            let bundlePath = record["bundle_path"] as? String ?? ""
            let location = try GuestSystemAppLocation(bundlePath: bundlePath)
            result["bundle_path"] = bundlePath
            result["container"] = location.containerPath
            result["app"] = location.appDirectoryName

            guard try bundleContainerExists(location) else {
                let unregistered = try unregisterSystemApp(bundlePath, id: id)
                result["unregistered"] = unregistered["unregistered"] as? Bool ?? false
                result["status"] = "unregistered_stale"
                result["removed"] = true
                result["backup"] = NSNull()
                return result
            }
            try checkBundleIdentifier(location, id)

            result["backup"] = NSNull()
            if backup {
                let made = try backUpContainer(id, location)
                result["backup"] = made.path
                result["backup_method"] = made.method
            }
            do {
                let unregistered = try unregisterSystemApp(bundlePath, id: id)
                result["unregistered"] = unregistered["unregistered"] as? Bool ?? false
                if let attempts = unregistered["attempts"] as? Int, attempts > 1 {
                    result["unregister_attempts"] = attempts
                }
            } catch {
                if backup {
                    discardBackup(id)
                    result["backup"] = NSNull()
                }
                throw error
            }
            do {
                _ = try removePath(location.containerPath, recursive: true, force: true)
            } catch {
                throw GuestAPIError.operationFailed(
                    "\(id) is unregistered but its container \(location.containerPath) was not removed "
                        + "(\(describe(error))); "
                        + (backup ? "run apps.remove_system again to finish" : "remove it with files.remove"),
                )
            }
            result["status"] = "removed"
            result["removed"] = true
            if backup {
                discardBackup(id, in: GuestSystemAppPolicy.legacyBackupDirectory)
            }
        } catch {
            result["status"] = "failed"
            result["error"] = describe(error)
        }
        return result
    }

    static func finishInterruptedRemoval(_ id: String, result: [String: Any]) throws -> [String: Any] {
        var result = result
        result["status"] = "absent"
        result["backup"] = NSNull()
        guard let directory = GuestSystemAppPolicy.backupDirectory(holding: id, exists: pathExists) else { return result }
        let backupPath = GuestSystemAppPolicy.backupContainerPath(id, in: directory)
        result["backup"] = pathExists(backupPath) ? backupPath : NSNull()
        guard pathExists(GuestSystemAppPolicy.manifestPath(id, in: directory)), pathExists(backupPath) else { return result }
        let location = try readManifest(id, in: directory).location()
        guard try bundleContainerExists(location) else { return result }
        try checkBundleIdentifier(location, id)
        _ = try removePath(location.containerPath, recursive: true, force: true)
        result["container"] = location.containerPath
        result["app"] = location.appDirectoryName
        result["status"] = "removed"
        result["removed"] = true
        return result
    }

    static func backUpContainer(
        _ id: String,
        _ location: GuestSystemAppLocation,
    ) throws -> (path: String, method: String) {
        let files = FileManager.default
        try prepareBackupDirectory()
        let destination = GuestSystemAppPolicy.backupContainerPath(id)
        let staging = destination + ".partial"
        if pathExists(staging) {
            try files.removeItem(atPath: staging)
        }
        var method = "clone"
        if clonefile(location.containerPath, staging, UInt32(CLONE_NOFOLLOW)) != 0 {
            let reason = String(cString: strerror(errno))
            if pathExists(staging) {
                try? files.removeItem(atPath: staging)
            }
            if let copyFailure = preservingCopy(location.containerPath, to: staging) {
                try? files.removeItem(atPath: staging)
                throw GuestAPIError.operationFailed(
                    "Could not back up \(location.containerPath): clone failed (\(reason)), copy failed (\(copyFailure))",
                )
            }
            method = "copy"
        }
        if pathExists(destination) {
            try files.removeItem(atPath: destination)
        }
        guard rename(staging, destination) == 0 else {
            let reason = String(cString: strerror(errno))
            try? files.removeItem(atPath: staging)
            throw GuestAPIError.operationFailed("Could not move the backup into place: \(reason)")
        }
        let manifest = GuestSystemAppManifest(bundleID: id, location: location, removedAt: Date())
        do {
            try manifest.encoded().write(
                to: URL(fileURLWithPath: GuestSystemAppPolicy.manifestPath(id)),
                options: .atomic,
            )
        } catch {
            try? files.removeItem(atPath: destination)
            throw GuestAPIError.operationFailed("Could not write the backup manifest: \(describe(error))")
        }
        return (destination, method)
    }

    static func prepareBackupDirectory() throws {
        let directory = GuestSystemAppPolicy.backupDirectory
        try FileManager.default.createDirectory(
            atPath: (directory as NSString).deletingLastPathComponent,
            withIntermediateDirectories: true,
            attributes: [.posixPermissions: 0o755],
        )
        if mkdir(directory, 0o700) != 0, errno != EEXIST {
            throw GuestAPIError.operationFailed("Could not create \(directory): \(String(cString: strerror(errno)))")
        }
        var info = stat()
        guard lstat(directory, &info) == 0, info.st_mode & mode_t(S_IFMT) == mode_t(S_IFDIR), info.st_uid == 0 else {
            throw GuestAPIError.operationFailed("\(directory) is not a directory owned by root")
        }
        if info.st_mode & 0o777 != 0o700 {
            _ = chmod(directory, 0o700)
        }
    }

    static func preservingCopy(_ source: String, to destination: String) -> String? {
        let flags = copyfile_flags_t(COPYFILE_ALL | COPYFILE_RECURSIVE | COPYFILE_NOFOLLOW)
        guard copyfile(source, destination, nil, flags) == 0 else {
            return String(cString: strerror(errno))
        }
        return nil
    }

    static func discardBackup(_ id: String, in directory: String = GuestSystemAppPolicy.backupDirectory) {
        try? FileManager.default.removeItem(atPath: GuestSystemAppPolicy.backupContainerPath(id, in: directory))
        try? FileManager.default.removeItem(atPath: GuestSystemAppPolicy.manifestPath(id, in: directory))
    }

}
