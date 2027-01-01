// SPDX-License-Identifier: GPL-3.0-or-later

struct Info {
    var path: String
    var count: Int
}

func load() -> [String: Any] { [:] }
func rows() -> [[String: Any]] { [] }
func maybe() -> Info? { nil }
func values() -> [String: Int] { [:] }

func dictSubscript() -> [String: Any] {
    let table: [String: Int] = values()
    return ["count": table["a"]]
}

func optionalChain() -> [String: Any] {
    let info = maybe()
    return ["name": info?.path]
}

func optionalMap() -> [String: Any] {
    return ["size": maybe().map { $0.count }]
}

func coalesced() -> [String: Any] {
    let info = maybe()
    return ["path": info?.path ?? ""]
}

func castAny(n: Int) -> [String: Any] {
    return ["n": n as Any]
}

func tryOptional() -> [String: Any] {
    let table = try? values()
    return ["info": table]
}

func literalArrays() -> [String: Any] {
    let names = ["a", "b"]
    let ints = [1, 2]
    return ["names": names.map { $0 }, "ints": ints.filter { $0 > 1 }]
}

func switchValue(flag: Int) -> [String: Any] {
    let text = switch flag {
    case 0: "zero"
    default: "other"
    }
    return ["level": text]
}

func ifValue(flag: Bool) -> [String: Any] {
    let n = if flag { 1 } else { 2 }
    return ["level": n]
}

func localClosure() -> [String: Any] {
    let make = { "label" }
    return ["label": make()]
}

func reduceInto() -> [String: Any] {
    let total = rows().reduce(into: [String: Int]()) { $0["x"] = 1 }
    return ["total": total]
}

func shapeRead() -> [String: Any] {
    let source = load()
    var out: [String: Any] = [:]
    out["name"] = "n"
    let copy = out
    return ["name": copy["name"] ?? ""]
}
