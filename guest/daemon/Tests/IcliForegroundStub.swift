// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

public enum IcliError: Error {
    case failed(String), unavailable(String)
    public var code: String { "unavailable" }
    public var message: String { switch self { case let .failed(s), let .unavailable(s): s } }
}

public enum SemanticInputWitness {
    nonisolated(unsafe) public static var foreground: [String: Any] = [:]
    nonisolated(unsafe) public static var apps: [[String: Any]] = []
    nonisolated(unsafe) public static var processes: [[String: Any]]? = []
    nonisolated(unsafe) public static var axPID = 42
    nonisolated(unsafe) public static var elements: [[String: Any]] = []
    nonisolated(unsafe) public static var truncated = false
    nonisolated(unsafe) public static var queriedWidths: [Double] = []
    nonisolated(unsafe) public static var afterQuery: (() -> Void)?
}
public func frontmostApp() -> [String: Any] { SemanticInputWitness.foreground }
public func runningApps() throws -> [String: Any] { ["apps": SemanticInputWitness.apps] }
public func listProcesses(filter: String?) throws -> [String: Any] {
    guard let rows = SemanticInputWitness.processes else { throw IcliError.failed("process list unavailable") }
    return ["processes": rows, "count": rows.count]
}
