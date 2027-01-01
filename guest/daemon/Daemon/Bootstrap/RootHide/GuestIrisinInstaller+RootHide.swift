// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation

extension GuestIrisinInstaller {
    static let roothideParent = "/private/var/containers/Bundle/Application"
    static let roothideRoot = roothideParent + "/.jbroot-000114514191980C"

    static func roothideName(_ name: String) -> Bool {
        guard name.range(of: "^\\.jbroot-[0-9a-fA-F]{16}$", options: .regularExpression) != nil,
              let value = UInt64(name.dropFirst(8), radix: 16)
        else { return false }
        let check = (1 ... 7).reduce(UInt8(0)) {
            $0 ^ UInt8(truncatingIfNeeded: value >> ($1 * 8))
        }
        return check == UInt8(truncatingIfNeeded: value)
    }

    static func roothideRoots() throws -> [String] {
        guard try directoryExistsWithoutSymlink(roothideParent) else { return [] }
        return try FileManager.default.contentsOfDirectory(atPath: roothideParent)
            .sorted()
            .filter(roothideName)
            .map { roothideParent + "/" + $0 }
    }

    static func roothideBootstrapRoot(detected: String?) throws -> String {
        let others = try roothideRoots().filter { $0 != roothideRoot && isDirectory($0) }
        guard detected == nil || detected == roothideRoot, others.isEmpty else {
            throw GuestAPIError.operationFailed("Another RootHide bootstrap exists; uninstall it first")
        }
        return roothideRoot
    }

    static func repairRootHide(root: String) throws -> [String: Any] {
        try ensureRootHideLinks(root: root)
        let resigned = ensureRootHideDylibSignatures(root: root)
        if !resigned.isEmpty {
            NSLog("vphoned: RootHide ad-hoc re-signed dylibs: %@", resigned.joined(separator: ", "))
        }
        return try ensureRootHideBase(root: root)
    }
}

extension GuestIrisinInstaller {
    static func ensureRootHideLinks(root: String) throws {
        guard try directoryExistsWithoutSymlink(root) else {
            throw GuestAPIError.operationFailed("RootHide bootstrap root is missing: \(root)")
        }
        let files = FileManager.default

        func resolveRealPath(_ p: String) -> String? {
            guard let resolved = realpath(p, nil) else { return nil }
            defer { free(resolved) }
            return String(cString: resolved)
        }
        let canonicalRoot = resolveRealPath(root) ?? root

        func link(_ path: String, target: String) throws {
            var info = stat()
            if lstat(path, &info) == 0 {
                guard info.st_mode & mode_t(S_IFMT) == mode_t(S_IFLNK) else {
                    throw GuestAPIError.operationFailed("RootHide loader link is not a symlink: \(path)")
                }
                let rawTarget = try files.destinationOfSymbolicLink(atPath: path)
                let resolvedTarget = resolveRealPath(path)
                guard rawTarget == target || resolvedTarget == canonicalRoot else {
                    throw GuestAPIError.operationFailed("RootHide loader link has an unexpected target: \(path)")
                }
                return
            }
            guard errno == ENOENT else {
                throw GuestAPIError.operationFailed("Could not inspect RootHide loader link: \(path)")
            }
            try files.createSymbolicLink(atPath: path, withDestinationPath: target)
        }

        try link(root + "/.jbroot", target: ".")
        for relative in ["bin", "sbin", "usr/bin", "usr/sbin", "usr/lib", "usr/libexec", "usr/lib/pam"] {
            var directory = root
            for component in relative.split(separator: "/") {
                directory += "/" + component
                if try !directoryExistsWithoutSymlink(directory) {
                    try files.createDirectory(atPath: directory, withIntermediateDirectories: false)
                }
            }
            let depth = relative.split(separator: "/").count
            let target = String(repeating: "../", count: depth) + ".jbroot"
            try link(directory + "/.jbroot", target: target)
        }
        let seeded = ensureRootHideMachOLinks(root: root)
        if !seeded.isEmpty {
            NSLog("vphoned: RootHide loader links: %@", seeded.joined(separator: ", "))
        }
    }

    static func ensureRootHideMachOLinks(root: String) -> [String] {
        let files = FileManager.default
        let skipped: Set = ["usr/share", "usr/include"]
        var linked: Set<String> = []
        var created: [String] = []
        for top in ["bin", "sbin", "usr", "Library"] {
            guard (try? directoryExistsWithoutSymlink(root + "/" + top)) == true,
                  let walk = files.enumerator(atPath: root + "/" + top)
            else { continue }
            while let entry = walk.nextObject() as? String {
                let relative = top + "/" + entry
                switch walk.fileAttributes?[.type] as? FileAttributeType {
                case .typeDirectory?:
                    if skipped.contains(relative) {
                        walk.skipDescendants()
                    }
                    continue
                case .typeRegular?:
                    break
                default:
                    continue
                }
                let directory = (relative as NSString).deletingLastPathComponent
                let link = root + "/" + directory + "/.jbroot"
                guard !linked.contains(directory) else { continue }
                var info = stat()
                if lstat(link, &info) == 0 {
                    linked.insert(directory)
                    continue
                }
                guard errno == ENOENT, isMachO(root + "/" + relative) else { continue }
                linked.insert(directory)
                let depth = directory.split(separator: "/").count
                let target = String(repeating: "../", count: depth) + ".jbroot"
                if (try? files.createSymbolicLink(atPath: link, withDestinationPath: target)) != nil {
                    created.append("/" + directory)
                }
            }
        }
        return created
    }

    static func ensureRootHideDylibSignatures(root: String) -> [String] {
        let files = FileManager.default
        let skipped: Set = ["usr/share", "usr/include", "Library/dpkg", "Library/Caches"]
        var resigned: [String] = []
        for top in ["usr", "Library"] {
            guard (try? directoryExistsWithoutSymlink(root + "/" + top)) == true,
                  let walk = files.enumerator(atPath: root + "/" + top)
            else { continue }
            while let entry = walk.nextObject() as? String {
                let relative = top + "/" + entry
                switch walk.fileAttributes?[.type] as? FileAttributeType {
                case .typeDirectory?:
                    if skipped.contains(relative) {
                        walk.skipDescendants()
                    }
                    continue
                case .typeRegular?:
                    break
                default:
                    continue
                }
                let path = root + "/" + relative
                guard isMachO(path) else { continue }
                let url = URL(fileURLWithPath: path)
                guard VPhoneSigner.needsAdHocLibraryResign(fileAt: url) else { continue }
                do {
                    if try VPhoneSigner.upgradeAdHocLibrary(fileAt: url) {
                        resigned.append("/" + relative)
                    }
                } catch {
                    NSLog("vphoned: could not ad-hoc re-sign %@: %@", path, String(describing: error))
                }
            }
        }
        return resigned
    }

    static func repairRootHidePackages(root: String) {
        let seeded = ensureRootHideMachOLinks(root: root)
        if !seeded.isEmpty {
            NSLog("vphoned: RootHide loader links: %@", seeded.joined(separator: ", "))
        }
        let resigned = ensureRootHideDylibSignatures(root: root)
        if !resigned.isEmpty {
            NSLog("vphoned: RootHide ad-hoc re-signed dylibs: %@", resigned.joined(separator: ", "))
        }
        do {
            let base = try ensureRootHideBase(root: root)
            if base["created"] as? [String] != [] {
                NSLog("vphoned: RootHide bootstrap base: %@", String(describing: base))
            }
        } catch {
            NSLog("vphoned: could not repair RootHide bootstrap: %@", String(describing: error))
        }
    }

    static func isMachO(_ path: String) -> Bool {
        let descriptor = open(path, O_RDONLY | O_NOFOLLOW)
        guard descriptor >= 0 else { return false }
        defer { close(descriptor) }
        var magic: UInt32 = 0
        guard read(descriptor, &magic, 4) == 4 else { return false }
        return [0xFEED_FACF, 0xCFFA_EDFE, 0xCAFE_BABE, 0xBEBA_FECA].contains(magic)
    }
}
