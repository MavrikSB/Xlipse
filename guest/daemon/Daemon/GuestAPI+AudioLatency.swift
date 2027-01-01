// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit

extension GuestAPI {
    private static let hostLatencyDomain = "com.apple.coreaudio"
    private static let hostLatencyKey = "VPhoneVirtIOSoundHostLatency"
    private static let hostLatencyNotification = "com.vphone.audio.host-latency"

    static func executeAudioLatency(_ m: AudioLatencyMethod, _ params: [String: Any]) throws -> [String: Any] {
        switch m {
        case .audioHostLatency:
            let stored = storedHostLatency()
            guard params["seconds"] != nil else {
                return ["seconds": stored]
            }
            let seconds = try requiredNumber(params, "seconds")
            guard seconds >= 0, seconds <= 1 else {
                throw GuestAPIError.invalidRequest("seconds must be between 0 and 1")
            }
            guard abs(seconds - stored) >= 0.000_01 else {
                return ["seconds": stored, "changed": false]
            }
            _ = try writePreference(
                domain: hostLatencyDomain,
                key: hostLatencyKey,
                value: .float(seconds),
                notify: hostLatencyNotification,
            )
            NSLog("vphoned: host audio latency %.1f ms -> %.1f ms", stored * 1000, seconds * 1000)
            return ["seconds": seconds, "changed": true]
        }
    }

    private static func storedHostLatency() -> Double {
        let value = CFPreferencesCopyValue(
            hostLatencyKey as CFString, hostLatencyDomain as CFString, "mobile" as CFString, kCFPreferencesAnyHost,
        )
        return (value as? NSNumber)?.doubleValue ?? 0
    }
}
