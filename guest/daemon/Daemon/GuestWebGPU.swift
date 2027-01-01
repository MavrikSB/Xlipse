// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit

enum GuestWebGPU {
    private static let paravirtGPUDriver =
        "/System/Library/Extensions/AppleParavirtGPUMetalIOGPUFamily.bundle"
    private static let domain = ".GlobalPreferences"
    private static let key = "WebKitAllowWebGPUOnVMs"

    static func allowOnStartup() {
        #if !os(tvOS) && !os(watchOS)
        guard GuestRuntimePlatform.isIOS,
              FileManager.default.fileExists(atPath: paravirtGPUDriver)
        else { return }
        let stored = CFPreferencesCopyValue(
            key as CFString,
            domain as CFString,
            "mobile" as CFString,
            kCFPreferencesAnyHost,
        )
        guard stored == nil else { return }
        do {
            _ = try writePreference(domain: domain, key: key, value: .bool(true))
            NSLog(
                "vphoned: WebGPU: %@ stored YES; the WebKit GPU process reads it at its next launch",
                key,
            )
        } catch {
            NSLog("vphoned: WebGPU: %@: %@", key, String(describing: error))
        }
        #endif
    }
}
