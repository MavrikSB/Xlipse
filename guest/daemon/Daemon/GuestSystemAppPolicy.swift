// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum GuestSystemAppPolicy {
    static let containersRoot = "/private/var/containers/Bundle/Application"
    static let backupDirectory = "/private/var/db/vphoned/removed-system-apps"
    static let legacyBackupDirectory = "/private/var/mobile/Library/removed-system-apps"
    static let backupDirectories = [backupDirectory, legacyBackupDirectory]
    static let backupSuffix = ".container"
    static let manifestSuffix = ".manifest.json"

    static func validateBundleID(_ bundleID: String) throws(GuestSystemAppPolicyError) {
        let allowed = CharacterSet(charactersIn: "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")
        guard !bundleID.isEmpty, bundleID.count <= 255,
              bundleID.unicodeScalars.allSatisfy(allowed.contains),
              !bundleID.contains("..")
        else {
            throw .invalidBundleID(bundleID)
        }
        guard bundleID.hasPrefix("com.apple."), bundleID.count > "com.apple.".count else {
            throw .notSystemApp(bundleID)
        }
    }

    static func backupContainerPath(_ bundleID: String, in directory: String = backupDirectory) -> String {
        directory + "/" + bundleID + backupSuffix
    }

    static func manifestPath(_ bundleID: String, in directory: String = backupDirectory) -> String {
        directory + "/" + bundleID + manifestSuffix
    }

    static func isLegacy(_ directory: String) -> Bool {
        directory == legacyBackupDirectory
    }

    static func backupDirectory(holding bundleID: String, exists: (String) -> Bool) -> String? {
        backupDirectories.first { exists(manifestPath(bundleID, in: $0)) }
            ?? backupDirectories.first { exists(backupContainerPath(bundleID, in: $0)) }
    }

    static func restoreCopiesAcrossVolumes(renameErrno code: Int32) -> Bool {
        code == EXDEV
    }

    static func bundleID(forBackupEntry name: String) -> String? {
        for suffix in [backupSuffix, manifestSuffix] where name.hasSuffix(suffix) {
            let id = String(name.dropLast(suffix.count))
            return (try? validateBundleID(id)) == nil ? nil : id
        }
        return nil
    }
}

enum GuestSystemAppPolicyError: Error, Equatable, CustomStringConvertible {
    case invalidBundleID(String)
    case notSystemApp(String)
    case notInBundleContainer(String)
    case invalidManifest(String)

    var description: String {
        switch self {
        case let .invalidBundleID(id):
            "\(id) is not a bundle identifier"
        case let .notSystemApp(id):
            "\(id) is not an Apple app; only removable system apps can be removed this way"
        case let .notInBundleContainer(path):
            "\(path) is not in a bundle container under \(GuestSystemAppPolicy.containersRoot); "
                + "apps in /Applications or /System are part of the system volume and are not removed"
        case let .invalidManifest(reason):
            "The backup manifest is not usable: \(reason)"
        }
    }
}

struct GuestSystemAppLocation: Equatable {
    let containerUUID: String
    let appDirectoryName: String

    var containerPath: String {
        GuestSystemAppPolicy.containersRoot + "/" + containerUUID
    }

    var appPath: String {
        containerPath + "/" + appDirectoryName
    }

    init(bundlePath: String) throws(GuestSystemAppPolicyError) {
        var path = bundlePath
        while path.count > 1, path.hasSuffix("/") {
            path.removeLast()
        }
        if path.hasPrefix("/var/") {
            path = "/private" + path
        }
        let root = GuestSystemAppPolicy.containersRoot + "/"
        guard path.hasPrefix(root) else { throw .notInBundleContainer(bundlePath) }
        let parts = path.dropFirst(root.count).split(separator: "/", omittingEmptySubsequences: false).map(String.init)
        guard parts.count == 2,
              let uuid = UUID(uuidString: parts[0]), uuid.uuidString == parts[0].uppercased(),
              Self.isAppDirectoryName(parts[1])
        else {
            throw .notInBundleContainer(bundlePath)
        }
        containerUUID = parts[0]
        appDirectoryName = parts[1]
    }

    init(containerUUID: String, appDirectoryName: String) throws(GuestSystemAppPolicyError) {
        try self.init(bundlePath: GuestSystemAppPolicy.containersRoot + "/" + containerUUID + "/" + appDirectoryName)
    }

    private static func isAppDirectoryName(_ name: String) -> Bool {
        name.hasSuffix(".app") && name.count > 4 && !name.hasPrefix(".") && !name.contains("/")
    }
}

struct GuestSystemAppManifest: Codable, Equatable {
    static let currentVersion = 1

    let version: Int
    let bundleID: String
    let containerUUID: String
    let appDirectoryName: String
    let containerPath: String
    let removedAt: Date

    enum CodingKeys: String, CodingKey {
        case version
        case bundleID = "bundle_id"
        case containerUUID = "container_uuid"
        case appDirectoryName = "app"
        case containerPath = "container_path"
        case removedAt = "removed_at"
    }

    init(bundleID: String, location: GuestSystemAppLocation, removedAt: Date) {
        version = Self.currentVersion
        self.bundleID = bundleID
        containerUUID = location.containerUUID
        appDirectoryName = location.appDirectoryName
        containerPath = location.containerPath
        self.removedAt = removedAt
    }

    func location() throws(GuestSystemAppPolicyError) -> GuestSystemAppLocation {
        try GuestSystemAppPolicy.validateBundleID(bundleID)
        return try GuestSystemAppLocation(containerUUID: containerUUID, appDirectoryName: appDirectoryName)
    }

    func encoded() throws -> Data {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        encoder.dateEncodingStrategy = .iso8601
        return try encoder.encode(self)
    }

    static func decode(_ data: Data, expectedBundleID: String) throws(GuestSystemAppPolicyError) -> Self {
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        let manifest: Self
        do {
            manifest = try decoder.decode(Self.self, from: data)
        } catch {
            throw .invalidManifest("it is not a manifest (\(error.localizedDescription))")
        }
        guard manifest.version == currentVersion else {
            throw .invalidManifest("version \(manifest.version) is not \(currentVersion)")
        }
        guard manifest.bundleID == expectedBundleID else {
            throw .invalidManifest("it names \(manifest.bundleID), not \(expectedBundleID)")
        }
        _ = try manifest.location()
        return manifest
    }
}

enum GuestAppUnregistration {
    static let settleTimeout: TimeInterval = 2.5
    static let pollInterval: TimeInterval = 0.1
    static let attempts = 2

    enum Next: Equatable {
        case done
        case wait
        case retry
        case fail
    }

    static func next(registered: Bool, attempt: Int, waited: TimeInterval) -> Next {
        guard registered else { return .done }
        guard waited >= settleTimeout else { return .wait }
        return attempt < attempts ? .retry : .fail
    }
}
