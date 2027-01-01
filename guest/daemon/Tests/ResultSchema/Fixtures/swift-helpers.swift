// SPDX-License-Identifier: GPL-3.0-or-later

func plainKeys() -> [String: Any] {
    return ["id": "x", "count": 1]
}

func optionalKeys(flag: Bool) -> [String: Any] {
    var out: [String: Any] = ["id": "x"]
    if flag { out["extra"] = true }
    return out
}

func returnsHelper() throws -> [String: Any] {
    return try plainKeys()
}

func boundHelper(flag: Bool) -> [String: Any] {
    var out = plainKeys()
    out["sure"] = true
    if flag { out["late"] = 1.5 }
    return out
}

func viaOptionalHelper() -> [String: Any] {
    return optionalKeys(flag: true)
}

func mergeStatement(flag: Bool) -> [String: Any] {
    var out: [String: Any] = ["mine": "m"]
    out.merge(plainKeys()) { current, _ in current }
    out.merge(optionalKeys(flag: flag)) { current, _ in current }
    if flag {
        out.merge(["tail": 1]) { current, _ in current }
    }
    return out
}

func mergingReturn() -> [String: Any] {
    return plainKeys().merging(["z": 1]) { current, _ in current }
}

func mergingHelpers() -> [String: Any] {
    return plainKeys().merging(optionalKeys(flag: false)) { current, _ in current }
}

func nestedAssignments(items: [Int], flag: Bool) -> [String: Any] {
    var out: [String: Any] = ["base": "b"]
    for _ in items { out["f"] = 1 }
    if flag { out["i"] = 2 }
    items.forEach { _ in out["c"] = true }
    return out
}

func viaNested() -> [String: Any] {
    return nestedAssignments(items: [], flag: false)
}

func ping(_ n: Int) -> [String: Any] {
    if n > 0 { return pong(n - 1) }
    return ["p": 1]
}

func pong(_ n: Int) -> [String: Any] {
    if n > 0 { return ping(n - 1) }
    return ["q": "x"]
}

func unresolvableHelper() -> [String: Any] {
    let first = 1
    return missingHelper(first)
}

func twin() -> [String: Any] { return ["one": 1] }
func twin() -> [String: Any] { return ["two": 2] }
func ambiguousHelper() -> [String: Any] {
    return twin()
}

func widgets() -> [String: Any] {
    return ["widgets": [["a": "first", "x": 1], ["a": "second"]], "total": 2]
}

func widgetsAppended(flag: Bool) -> [String: Any] {
    var list: [[String: Any]] = []
    var entry: [String: Any] = ["a": "s"]
    if flag { entry["x"] = 1 }
    list.append(entry)
    list.append(["a": "t"])
    return ["widgets": list]
}

func widgetInfo(_ id: String) throws -> [String: Any] {
    let items = try widgets()["widgets"] as? [[String: Any]] ?? []
    guard let item = items.first(where: { $0["a"] as? String == id }) else { throw Failure() }
    var info = item
    return info
}

func widgetAdded(_ id: String, flag: Bool) throws -> [String: Any] {
    let items = try widgets()["widgets"] as? [[String: Any]] ?? []
    guard let item = items.first else { throw Failure() }
    var info = item
    if flag { info["note"] = "n" }
    return info
}

func widgetLoop() throws -> [String: Any] {
    let rows = widgetsAppended(flag: true)["widgets"] as? [[String: Any]] ?? []
    for row in rows {
        return row
    }
    throw Failure()
}

func envelopeCall() throws -> [String: Any] {
    guard let json = vp_demo_copy_json() else { throw Failure() }
    defer { free(json) }
    let data = Data(bytes: json, count: strlen(json))
    guard let envelope = try JSONSerialization.jsonObject(with: data) as? [String: Any] else { throw Failure() }
    guard envelope["ok"] as? Bool == true else { throw Failure() }
    return envelope["result"] as? [String: Any] ?? [:]
}

func envelopeOpen() throws -> [String: Any] {
    guard let json = vp_open_copy_json() else { throw Failure() }
    let data = Data(bytes: json, count: strlen(json))
    guard let envelope = try JSONSerialization.jsonObject(with: data) as? [String: Any] else { throw Failure() }
    return envelope["result"] as? [String: Any] ?? [:]
}

func dispatchEnvelope(_ m: Method) throws -> [String: Any] {
    switch m {
    case .get:
        return try envelopeCall()
    }
}

func envelopeNested() throws -> [String: Any] {
    guard let json = vp_nested_copy_json() else { throw Failure() }
    let data = Data(bytes: json, count: strlen(json))
    guard let envelope = try JSONSerialization.jsonObject(with: data) as? [String: Any] else { throw Failure() }
    return envelope["result"] as? [String: Any] ?? [:]
}

func listRows() throws -> [String: Any] {
    var rows = decodeRows(takeCString(icli_rows_json()))
    rows.append(contentsOf: scanRows())
    rows = uniqued(rows)
    return ["rows": rows, "count": rows.count]
}

func scanRows() -> [[String: Any]] {
    var extra: [[String: Any]] = []
    for name in names { extra.append(["id": "scanned", "extra": true]) }
    return extra
}

func rowInfo() throws -> [String: Any] {
    let rows = try listRows()["rows"] as? [[String: Any]] ?? []
    guard let row = rows.first else { throw Failure() }
    var info = row
    return info
}

func inoutStatus(_ label: String) throws -> [String: Any] {
    var payload: [String: Any] = ["label": label, "running": false]
    var domains: [String] = []
    each { service in
        mergeService(service, into: &payload)
    }
    payload["domains"] = domains
    return payload
}

func inoutTop() -> [String: Any] {
    var out: [String: Any] = [:]
    fill(&out)
    return out
}

func fill(_ target: inout [String: Any]) {
    target["always"] = true
    if flag { target["sometimes"] = "x" }
}

func mergeService(_ service: [String: Any], into row: inout [String: Any]) {
    let pid = (service["PID"] ?? service["pid"]) as? Int ?? 0
    if pid > 0 || row["pid"] == nil {
        row["pid"] = pid
        row["running"] = pid > 0
        row["last_exit"] = service["LastExitStatus"] ?? 0
    }
    if let program = service["Program"] {
        row["program"] = program
    }
}

func appPath() -> String { return "/Applications/X.app" }
func pidCount() -> Int { return 1 }
func otherCount() -> Int { return 2 }
func storedName() -> String? { return nil }
func registrationInfo() -> [String: Any] { return ["ok": true] }

func nullableKeys(installed: Bool, path: String?, pid: Int?) -> [String: Any] {
    return [
        "app_path": installed ? appPath() : NSNull(),
        "registration": installed ? registrationInfo() : NSNull(),
        "name": storedName() ?? NSNull(),
        "pid": pid ?? NSNull(),
        "udid": NSNull(),
        "cast": path as Any? ?? NSNull(),
        "plain": pid as Any?,
        "helper": pidCount(),
        "defaulted": storedName() ?? "",
    ]
}

func nullAcrossReturns(flag: Bool) -> [String: Any] {
    if flag { return ["v": pidCount()] }
    return ["v": NSNull()]
}

func samePaths(flag: Bool) -> [String: Any] {
    var out: [String: Any] = ["info": registrationInfo(), "ternary": flag ? pidCount() : otherCount()]
    if flag {
        out["both"] = pidCount()
        out["diff"] = pidCount()
    } else {
        out["both"] = 7
        out["diff"] = appPath()
    }
    return out
}

func unresolvedHelper() -> [String: Any] {
    return missingDictionary()
}

func setOrUnset(_ m: Method, _ params: [String: Any]) throws -> [String: Any] {
    switch m {
    case .set:
        return try storeValue("k", value: params["v"] as? String)
    case .unset:
        return try storeValue("k", value: nil)
    }
}

func storeValue(_ key: String, value: String?) throws -> [String: Any] {
    var payload: [String: Any] = ["key": key, "exists": value != nil]
    payload["value"] = value ?? NSNull()
    return payload
}

func applyOrClear(_ m: Method, _ params: [String: Any]) throws -> [String: Any] {
    switch m {
    case .apply:
        try applyStored(params["v"] as? String)
    case .clear:
        try applyStored(nil)
    }
}

func applyStored(_ udid: String?) throws -> [String: Any] {
    var state = storedState()
    guard state["udid"] as? String == udid else { throw Failure() }
    state["serial"] = appPath()
    return state
}

func storedState() -> [String: Any] {
    guard flag else { return ["udid": NSNull(), "path": NSNull()] }
    return ["udid": storedName() ?? NSNull(), "path": appPath()]
}
