// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import IcliKit

enum GuestCoreAnimationCompression {
    static let keys = ["CAEnableIOSurfaceCompression", "CAEnableFramebufferCompression", "CAEnableDeepFramebuffer"]
    private static let backboardd = "/usr/libexec/backboardd"

    static func applyOnStartup() {
        guard ProcessInfo.processInfo.operatingSystemVersion.majorVersion == 18 else { return }
        let app = kCFPreferencesAnyApplication, user = kCFPreferencesAnyUser, host = kCFPreferencesAnyHost
        let missing = keys.filter {
            (CFPreferencesCopyValue($0 as CFString, app, user, host) as? Bool) != false
        }
        guard !missing.isEmpty else { return }
        let values = Dictionary(uniqueKeysWithValues: keys.map { ($0, false) }) as CFDictionary
        CFPreferencesSetMultiple(values, nil, app, user, host)
        guard CFPreferencesSynchronize(app, user, host) else {
            NSLog("vphoned: CoreAnimation compression: cannot write the global preferences")
            return
        }
        let rows = (try? listProcesses(filter: "backboardd"))?["processes"] as? [[String: Any]] ?? []
        guard let pid = rows.first(where: { $0["executable"] as? String == backboardd })?["pid"] as? Int else {
            NSLog("vphoned: CoreAnimation compression: turned off (%@); backboardd not running yet", missing.joined(separator: ", "))
            return
        }
        guard kill(pid_t(pid), SIGKILL) == 0 else {
            NSLog("vphoned: CoreAnimation compression: kill(%d): %@", pid, String(cString: strerror(errno)))
            return
        }
        NSLog("vphoned: CoreAnimation compression: turned off (%@), restarted backboardd %d", missing.joined(separator: ", "), pid)
    }
}
