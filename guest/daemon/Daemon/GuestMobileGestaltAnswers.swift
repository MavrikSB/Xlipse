// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum GuestMobileGestaltAnswers {
    static let alwaysOnDisplay = ["2OOJf1VhaM7NxfRok3HbWQ", "j8/Omm6s1lsmTDFsXjsBfA"]

    enum Update: Equatable {
        case unreadable
        case present
        case updated(Data)
    }

    static func answeringYes(_ answers: [String], in cache: Data) -> Update {
        guard var plist = try? PropertyListSerialization.propertyList(from: cache, format: nil) as? [String: Any],
              var extra = plist["CacheExtra"] as? [String: Any]
        else { return .unreadable }
        guard answers.contains(where: { extra[$0] as? Bool != true }) else { return .present }
        for key in answers {
            extra[key] = true
        }
        plist["CacheExtra"] = extra
        guard let data = try? PropertyListSerialization.data(fromPropertyList: plist, format: .binary, options: 0) else {
            return .unreadable
        }
        return .updated(data)
    }
}
