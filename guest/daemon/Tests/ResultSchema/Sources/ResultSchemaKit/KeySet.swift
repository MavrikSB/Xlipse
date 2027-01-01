// SPDX-License-Identifier: GPL-3.0-or-later
public enum KeyType: String, Sendable {
    case string, integer, number, boolean, array, object, any, null
}

public enum Presence: Sendable {
    case required, optional
}

public struct ExtractedKey: Equatable, Sendable {
    public let name: String
    public var type: KeyType
    public var presence: Presence
    public var nullable: Bool

    public init(name: String, type: KeyType, presence: Presence, nullable: Bool = false) {
        self.name = name
        self.type = type
        self.presence = presence
        self.nullable = nullable
    }
}

public typealias KeyMap = [String: ExtractedKey]

public enum KeyMerge {
    public static func merge(_ keys: inout KeyMap, name: String, type: KeyType, presence: Presence, nullable: Bool = false) {
        if var existing = keys[name] {
            let unified = unify(existing, ExtractedKey(name: name, type: type, presence: presence, nullable: nullable))
            existing.type = unified.type
            existing.nullable = unified.nullable
            if presence == .required { existing.presence = .required }
            keys[name] = existing
        } else {
            keys[name] = ExtractedKey(name: name, type: type, presence: presence, nullable: nullable)
        }
    }

    static func unify(_ a: ExtractedKey, _ b: ExtractedKey) -> (type: KeyType, nullable: Bool) {
        unify((a.type, a.nullable), (b.type, b.nullable))
    }

    static func unify(
        _ a: (type: KeyType, nullable: Bool), _ b: (type: KeyType, nullable: Bool), integersAreNumbers: Bool = false
    ) -> (type: KeyType, nullable: Bool) {
        let nullable = a.nullable || b.nullable
        if a.type == b.type { return (a.type, nullable) }
        if a.type == .null { return (b.type, true) }
        if b.type == .null { return (a.type, true) }
        if integersAreNumbers, Set([a.type, b.type]) == [.integer, .number] { return (.number, nullable) }
        return (.any, nullable)
    }

    public static func union(_ sets: [KeyMap]) -> KeyMap {
        var result: KeyMap = [:]
        for set in sets {
            for (name, key) in set {
                if var existing = result[name] {
                    let unified = unify(existing, key)
                    existing.type = unified.type
                    existing.nullable = unified.nullable
                    result[name] = existing
                } else {
                    result[name] = key
                }
            }
        }
        for name in result.keys {
            let everywhere = sets.allSatisfy { $0[name]?.presence == .required }
            result[name]?.presence = everywhere ? .required : .optional
        }
        return result
    }
}

public func catalogCell(_ keys: [ExtractedKey]) -> String {
    if keys.isEmpty { return "-" }
    return keys.sorted { $0.name < $1.name }
        .map { "\($0.name):\($0.type.rawValue)\($0.nullable && $0.type != .null ? ":null" : "")\($0.presence == .optional ? "?" : "")" }
        .joined(separator: ",")
}
