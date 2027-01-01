// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum GuestSettingsValue {
    static func typedText(_ value: Any?, type: String?) -> (text: String, type: String)? {
        guard let value, !(value is NSNull) else { return nil }
        let type =
            type
                ?? (value is Bool
                    ? "bool"
                    : value is NSNumber
                    ? "float"
                    : value is String ? "string" : "json")
        guard type == "json" else { return (String(describing: value), type) }
        guard JSONSerialization.isValidJSONObject(value),
              let data = try? JSONSerialization.data(withJSONObject: value),
              let text = String(data: data, encoding: .utf8)
        else { return nil }
        return (text, type)
    }
}
