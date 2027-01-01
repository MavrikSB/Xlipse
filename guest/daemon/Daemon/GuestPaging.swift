// SPDX-License-Identifier: GPL-3.0-or-later
import CoreFoundation
import Foundation

enum GuestPaging {
    static let defaultLimit = 200
    static let maxLimit = 1000

    static func strictInt(_ value: Any?, name: String, range: ClosedRange<Int>) throws -> Int? {
        guard let value else { return nil }
        let expected = "\(name) must be an integer from \(range.lowerBound) to \(range.upperBound), got \(received(value))"
        guard let number = value as? NSNumber, CFGetTypeID(number) != CFBooleanGetTypeID() else {
            throw GuestAPIError.invalidRequest(expected)
        }
        let double = number.doubleValue
        guard double.isFinite, double == double.rounded(),
              double >= Double(range.lowerBound), double <= Double(range.upperBound)
        else { throw GuestAPIError.invalidRequest(expected) }
        return Int(double)
    }

    static func apply(_ result: [String: Any], _ paged: MethodSpec.Paged, _ params: [String: Any]) throws -> [String: Any] {
        let limit = try strictInt(params["limit"], name: "limit", range: 1 ... maxLimit) ?? defaultLimit
        guard let listed = result[paged.key] as? [Any] else {
            throw GuestAPIError.operationFailed("\(paged.key) is not a list")
        }
        let rows = sorted(listed, paged.order)
        var offset = 0
        if let cursor = params["cursor"] {
            guard let text = cursor as? String, !text.isEmpty, text.utf8.allSatisfy({ $0 >= 48 && $0 <= 57 }),
                  let parsed = Int(text), parsed <= rows.count
            else { throw GuestAPIError.invalidRequest("cursor is invalid; repeat the call without a cursor") }
            offset = parsed
        }
        let end = min(offset + limit, rows.count)
        var page = result
        page[paged.key] = Array(rows[offset ..< end])
        page["total"] = rows.count
        page["truncated"] = end < rows.count
        if end < rows.count { page["next_cursor"] = String(end) }
        if page["count"] != nil { page["count"] = end - offset }
        return page
    }

    static func sorted(_ rows: [Any], _ order: MethodSpec.PageOrder) -> [Any] {
        switch order {
        case .keep:
            return rows
        case .strings:
            return rows.sorted { ($0 as? String ?? "") < ($1 as? String ?? "") }
        case let .keys(keys):
            return rows.sorted { a, b in
                let (a, b) = (a as? [String: Any] ?? [:], b as? [String: Any] ?? [:])
                for key in keys {
                    if key == "pid" {
                        let (x, y) = (a[key] as? Int ?? -1, b[key] as? Int ?? -1)
                        if x != y { return x < y }
                    } else {
                        let (x, y) = (a[key] as? String ?? "", b[key] as? String ?? "")
                        if x != y { return x < y }
                    }
                }
                return false
            }
        }
    }

    private static func received(_ value: Any) -> String {
        if let string = value as? String { return "\"\(string)\"" }
        if let number = value as? NSNumber {
            return CFGetTypeID(number) == CFBooleanGetTypeID() ? (number.boolValue ? "true" : "false") : "\(number)"
        }
        return "\(value)"
    }
}
