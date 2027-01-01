// SPDX-License-Identifier: GPL-3.0-or-later

struct Probe {
    var pid: Int32
    var name: String
    var alive: Bool
    var pair: (code: Int, label: String)
    func status() -> Int { 0 }
    func describe(verbose: Bool) -> String { "" }
    func raw() -> [String: Any] { [:] }
}

enum Level: Int {
    case low = 1
}

func makeProbe() -> Probe { fatalError() }
func countThings() -> Int { 0 }
func table() -> [String: Any] { [:] }

func typedParam(probe: Probe) -> [String: Any] {
    return ["pid": probe.pid, "name": probe.name, "alive": probe.alive]
}

func typedLocalAndCalls() -> [String: Any] {
    let probe = makeProbe()
    return ["status": probe.status(), "described": probe.describe(verbose: true), "count": countThings()]
}

func tupleMembers(probe: Probe) -> [String: Any] {
    return ["code": probe.pair.code, "label": probe.pair.1]
}

func castsAndConversions(value: Any) -> [String: Any] {
    return [
        "as_int": value as! Int,
        "as_text": String(describing: value),
        "converted": Int("4") ?? 0,
        "optional_cast": (value as? Bool) ?? false,
    ]
}

func comparisons(a: Int, b: Int, value: Any) -> [String: Any] {
    return ["equal": a == b, "both": a > 1 && b < 2, "negated": !(a == b), "is_string": value is String]
}

func ternaries(flag: Bool) -> [String: Any] {
    return ["agree": flag ? 1 : 2, "disagree": flag ? 1 : "two"]
}

func coalescing(text: String?, scale: Double?) -> [String: Any] {
    return ["fallback": text ?? "none", "number": scale ?? 1]
}

func arithmetic(a: Int, b: Int, ratio: Double) -> [String: Any] {
    return ["sum": a + b * 2, "ratio": ratio * 2, "widest": max(a, b)]
}

func bindings(text: String?, numbers: [Int]) -> [String: Any] {
    var out: [String: Any] = [:]
    if let count = numbers.first { out["from_if"] = count }
    guard let value = text else { return out }
    out["from_guard"] = value
    for number in numbers { out["from_loop"] = number }
    return out
}

func destructuring(probe: Probe) -> [String: Any] {
    let (code, label) = probe.pair
    return ["code": code, "label": label]
}

func nestedFunction() -> [String: Any] {
    func measure() -> Int { 1 }
    return ["inner": measure()]
}

func arrays(names: [String]) -> [String: Any] {
    return ["names": names, "doubled": names.map { $0 + $0 }, "empty": [Int]()]
}

func rawValue(level: Level) -> [String: Any] {
    return ["level": level.rawValue]
}

func builtins(start: Date) -> [String: Any] {
    return ["process": getpid(), "date": Date().timeIntervalSince(start)]
}

func cStruct() -> [String: Any] {
    let size = probe_size()
    return ["width": size.width, "height": size.height]
}

func dynamic(box: Any, bag: [String: Any]) -> [String: Any] {
    return ["boxed": box, "subscript": bag["x"] ?? 0]
}

func shadowed(item: Int, boxes: [Any]) -> [String: Any] {
    var out: [String: Any] = [:]
    boxes.forEach { item in out["inner"] = item }
    return out
}
