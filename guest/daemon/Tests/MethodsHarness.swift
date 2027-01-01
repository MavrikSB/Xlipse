// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

@main
struct MethodsHarness {
    static func main() {
        let rows = kinds.flatMap { $0.entries() }.map { name, spec in
            (name, cell(spec.result.map { $0 + (spec.paged == nil ? [] : GuestMethodArea.pagingResult) }))
        }
        for (name, cell) in rows.sorted(by: { $0.0 < $1.0 }) { print("\(name)\t\(cell)") }
    }

    static func cell(_ result: [ResultKey]?) -> String {
        guard let result else { return "missing" }
        if result.isEmpty { return "-" }
        return result.sorted { $0.name < $1.name }.map { key in
            let presence = key.presence == .optional ? "?" : key.presence == .hidden ? "~" : ""
            return "\(key.name):\(key.type.rawValue)\(key.isNullable && key.type != .null ? ":null" : "")\(presence)\(key.isOpen ? "*" : "")"
        }.joined(separator: ",")
    }
}
