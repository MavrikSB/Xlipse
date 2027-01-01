// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit

extension GuestAPI {
    static func executeTimeZone(_ m: TimeZoneMethod, _ params: [String: Any]) throws -> [String: Any] {
        switch m {
        case .timeTimezone:
            if let identifier = optionalString(params, "identifier") {
                return try setTimeZone(identifier)
            }
            if let automatic = params["automatic"] as? Bool {
                return try setAutomaticTimeZone(automatic)
            }
            return try timeZone()
        }
    }
}
