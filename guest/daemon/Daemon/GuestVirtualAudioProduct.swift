// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import IcliKit

enum GuestVirtualAudioProduct {
    private static let plugin = "/System/Library/Audio/Plug-Ins/HAL/VPhoneVirtIOSound.driver"
    private static let domain = "com.apple.audio.virtualaudio"
    private static let key = "ProductIDOverride"
    private static let settingsDomain = "com.apple.coreaudio"
    private static let settingsKey = "VPhoneVirtIOSoundProductID"

    static func storeOnStartup() {
        guard FileManager.default.fileExists(atPath: plugin) else { return }
        let product = product(machine: machine(), chosen: integer(settingsKey, in: settingsDomain))
        guard product != 0 else { return }
        let stored = integer(key, in: domain)
        guard stored != product else { return }
        do {
            _ = try writePreference(domain: domain, key: key, value: .int(Int64(product)))
            NSLog(
                "vphoned: VirtualAudio ProductIDOverride was %@, stored %d; audiomxd reads it at its next launch",
                stored.map(String.init) ?? "unset", product,
            )
        } catch {
            NSLog("vphoned: VirtualAudio ProductIDOverride: %@", String(describing: error))
        }
    }

    static func product(machine: String, chosen: Int?) -> Int {
        if let chosen, chosen >= 0 {
            return chosen
        }
        if machine == "AudioAccessory5,1" { return 4 }
        if machine == "Watch7,18" { return 4017 }
        return machine.hasPrefix("iPad") || machine.hasPrefix("iPhone") ? 8010 : 0
    }

    private static func integer(_ key: String, in domain: String) -> Int? {
        let value = CFPreferencesCopyValue(key as CFString, domain as CFString, "mobile" as CFString, kCFPreferencesAnyHost)
        return (value as? NSNumber)?.intValue
    }

    static func machine() -> String {
        var size = 0
        guard sysctlbyname("hw.machine", nil, &size, nil, 0) == 0, size > 0 else { return "" }
        var bytes = [CChar](repeating: 0, count: size + 1)
        guard sysctlbyname("hw.machine", &bytes, &size, nil, 0) == 0 else { return "" }
        return String(decoding: bytes.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
    }
}
