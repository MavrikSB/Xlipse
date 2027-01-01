// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

public struct ProducerError: Error, CustomStringConvertible, Equatable {
    public let message: String
    public init(_ message: String) { self.message = message }
    public var description: String { message }
}

public enum ProducerKind: String, Sendable {
    case plain = ""
    case sink, writer
}

public struct ProducerEntry: Equatable, Sendable {
    public let kind: ProducerKind
    public let isIcli: Bool
    public let path: String
    public let function: String

    public var text: String { (isIcli ? "icli:" : "") + path + "#" + function }
    public var token: String { (isIcli ? "icli " : "repo ") + path + "#" + function }

    public func url(repo: URL, icli: URL) -> URL {
        isIcli
            ? icli.appendingPathComponent("Sources").appendingPathComponent(path)
            : repo.appendingPathComponent(path)
    }

    public static func parse(_ raw: String) -> Result<ProducerEntry, ProducerError> {
        var rest = Substring(raw)
        var kind = ProducerKind.plain
        for candidate in [ProducerKind.sink, .writer] where rest.hasPrefix(candidate.rawValue + ":") {
            kind = candidate
            rest = rest.dropFirst(candidate.rawValue.count + 1)
        }
        var isIcli = false
        if rest.hasPrefix("icli:") {
            isIcli = true
            rest = rest.dropFirst(5)
        }
        let parts = rest.split(separator: "#", omittingEmptySubsequences: false)
        guard parts.count == 2 else {
            return .failure(ProducerError("entry '\(raw)' is not path#function"))
        }
        let path = String(parts[0]), function = String(parts[1])
        guard !path.isEmpty, !path.contains(":"), !path.hasPrefix("/"), !path.contains("..") else {
            return .failure(ProducerError("entry '\(raw)' has an invalid path"))
        }
        guard let first = function.unicodeScalars.first,
              first == "_" || CharacterSet.letters.contains(first),
              function.unicodeScalars.allSatisfy({ $0 == "_" || CharacterSet.alphanumerics.contains($0) })
        else {
            return .failure(ProducerError("entry '\(raw)' has an invalid function name"))
        }
        return .success(ProducerEntry(kind: kind, isIcli: isIcli, path: path, function: function))
    }
}

public struct ProducerMap {
    public let producers: [String: [ProducerEntry]]

    public static func parse(tsv: String, catalog: [String]) throws -> ProducerMap {
        let known = Set(catalog)
        var result: [String: [ProducerEntry]] = [:]
        let lines = tsv.split(separator: "\n", omittingEmptySubsequences: false)
        for (index, line) in lines.enumerated() {
            if line.isEmpty { continue }
            let number = index + 1
            func bad(_ reason: String) -> ProducerError { ProducerError("bad producer row \(number): \(reason)") }
            let columns = line.split(separator: "\t", omittingEmptySubsequences: false)
            guard columns.count == 2 else { throw bad("expected 2 tab-separated columns, found \(columns.count)") }
            let method = String(columns[0])
            guard known.contains(method) else { throw bad("method \(method) is not in methods-catalog.tsv") }
            guard result[method] == nil else { throw bad("duplicate method \(method)") }
            let field = String(columns[1])
            guard !field.isEmpty else { throw bad("empty producers for \(method)") }
            var entries: [ProducerEntry] = []
            for raw in field.split(separator: ";", omittingEmptySubsequences: false) {
                switch ProducerEntry.parse(String(raw)) {
                case .success(let entry): entries.append(entry)
                case .failure(let error): throw bad(error.message)
                }
            }
            result[method] = entries
        }
        for method in catalog where result[method] == nil {
            throw ProducerError("no producer: \(method); add a row to result-producers.tsv")
        }
        return ProducerMap(producers: result)
    }

    static func defines(_ text: String, function: String, swift: Bool) -> Bool {
        let name = NSRegularExpression.escapedPattern(for: function)
        let pattern = swift
            ? "\\bfunc\\s+\(name)\\s*[(<]"
            : "(?<![A-Za-z0-9_])\(name)\\s*\\([^;{}]*\\)\\s*\\{"
        return text.range(of: pattern, options: .regularExpression) != nil
    }
}
