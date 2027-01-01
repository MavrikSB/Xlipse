// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum GuestDeviceNameRule {
    static let maximumBytes = 255

    static func problem(_ name: String) -> String? {
        if name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            return "name must not be blank"
        }
        if name.unicodeScalars.contains(where: { $0.properties.generalCategory == .control }) {
            return "name must not contain a control character"
        }
        if name.utf8.count > maximumBytes {
            return "name must be at most \(maximumBytes) bytes in UTF-8"
        }
        return nil
    }
}
