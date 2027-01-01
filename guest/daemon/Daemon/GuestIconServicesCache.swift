// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import IcliKit

enum GuestIconServicesCache {
    static let storePath =
        "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.lsd.iconscache/Library/Caches/com.apple.IconsCache"
    static let transportMarker = "/usr/lib/vphone-ios18-gpu"
    private static let agent = "/System/Library/CoreServices/iconservicesagent"

    static func dropIfOlderThanGPUOnStartup() {
        guard let marker = birthTime(transportMarker), let store = birthTime(storePath),
              isEarlier(store, than: marker)
        else { return }
        do {
            try FileManager.default.removeItem(atPath: storePath)
        } catch {
            NSLog("vphoned: icon store: cannot remove %@: %@", storePath, error.localizedDescription)
            return
        }
        let rows = (try? listProcesses(filter: "iconservices"))?["processes"] as? [[String: Any]] ?? []
        for row in rows where row["executable"] as? String == agent {
            if let pid = row["pid"] as? Int { kill(pid_t(pid), SIGTERM) }
        }
        NSLog("vphoned: icon store predates the GPU transport, removed it; icons are drawn again")
    }

    private static func birthTime(_ path: String) -> timespec? {
        var status = stat()
        guard lstat(path, &status) == 0 else { return nil }
        return status.st_birthtimespec
    }

    private static func isEarlier(_ a: timespec, than b: timespec) -> Bool {
        a.tv_sec != b.tv_sec ? a.tv_sec < b.tv_sec : a.tv_nsec < b.tv_nsec
    }
}
