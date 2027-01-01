// SPDX-License-Identifier: GPL-3.0-or-later

func literalReturn() -> [String: Any] {
    return ["name": "x", "count": 3]
}

func boundVariable(flag: Bool) -> [String: Any] {
    var result: [String: Any] = ["path": "/tmp", "items": [1, 2]]
    result["flag"] = true
    if flag {
        result["note"] = "set"
    }
    return result
}

func emptyStart(items: [Int]) -> [String: Any] {
    var out = [String: Any]()
    out["a"] = "always"
    guard !items.isEmpty else { return out }
    out["b"] = 1
    for _ in items { out["c"] = false }
    items.forEach { _ in out["d"] = 1.5 }
    switch items.count {
    case 1: out["e"] = [:]
    default: break
    }
    return out
}

func multipleReturns(good: Bool) -> [String: Any] {
    if !good {
        return ["always": "a", "fail": true]
    }
    return ["always": "a", "ok": true]
}

func dispatcher(_ method: Method) -> [String: Any] {
    switch method {
    case .alpha:
        return ["a": "x", "shared": 1]
    case .beta, .gamma:
        return ["b": 2, "shared": 3]
    }
}

func dispatcherBound(_ method: Method, cond: Bool) -> [String: Any] {
    switch method {
    case .alpha:
        var r: [String: Any] = ["a": "x"]
        if cond { r["late"] = 1 }
        return r
    case .beta:
        var r: [String: Any] = ["b": 2]
        return r
    }
}

func typed(_ pasteboard: Pasteboard, value: Int?, flag: Bool) -> [String: Any] {
    let n: Int = 4
    let ratio: Double = 0.5
    let label = "x"
    var items: [String] = []
    let meta: [String: Any] = [:]
    let same = flag ? 1 : 2
    let mixed = flag ? 1 : "a"
    return [
        "count": n, "external": pasteboard.changeCount, "yes": true,
        "fallback": value ?? NSNull(), "ratio": ratio, "label": label,
        "items": items, "meta": meta, "parsed": Int(label), "same": same, "mixed": mixed,
    ]
}

struct Holder {
    var total: Int = 0
    let name: String

    func typedMember() -> [String: Any] {
        return ["total": self.total, "name": name]
    }
}
