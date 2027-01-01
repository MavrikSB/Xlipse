// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import IcliKit

extension GuestIrisinInstaller {
    static func shouldLoadBootstrapDaemons() -> Bool {
        var enabled: Int32 = 1
        var size = MemoryLayout<Int32>.size
        if sysctlbyname("kern.idroid.packages", &enabled, &size, nil, 0) == 0,
           size == MemoryLayout<Int32>.size
        {
            return enabled != 0
        }
        return true
    }
    static func loadBootstrapDaemons(layout: String, root: String) {
        let directory = root + "/Library/LaunchDaemons"
        guard let names = try? FileManager.default.contentsOfDirectory(atPath: directory) else { return }
        let plists = names.sorted().filter { $0.hasSuffix(".plist") }
        let startable = GuestBootstrapAccounts(root: root).startable(plists)
        if startable != plists {
            NSLog("vphoned: a password change is not in the account databases; SSH is not started")
        }
        for name in startable {
            let plist = directory + "/" + name
            do {
                if layout == "roothide" {
                    try patchRootHideDaemon(at: plist, root: root)
                }
                _ = try loadServices([plist], load: true, override: false)
            } catch {
                NSLog("vphoned: could not load bootstrap daemon %@: %@", plist, String(describing: error))
            }
        }
    }

    static func prepareBootstrapDaemons(_ paths: [String]) throws {
        guard let installation = try completedBootstrap(), installation.layout == "roothide" else { return }
        let root = installation.root
        let prefix = (root as NSString).standardizingPath + "/"
        for path in paths.map({ ($0 as NSString).standardizingPath }) where path.hasPrefix(prefix) {
            if isDirectory(path) {
                for name in try FileManager.default.contentsOfDirectory(atPath: path).sorted()
                    where name.hasSuffix(".plist")
                {
                    try patchRootHideDaemon(at: path + "/" + name, root: root)
                }
            } else if path.hasSuffix(".plist") {
                try patchRootHideDaemon(at: path, root: root)
            }
        }
    }
}
