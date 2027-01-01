// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum GuestLoginShellRule {
    static let seededShell = "/bin/sh"

    static let bootstrapShell = "/usr/bin/zsh"

    static func rewritingLoginShells(_ text: String) -> (text: String, changed: [String]) {
        var changed: [String] = []
        let lines = text.components(separatedBy: "\n").map { line -> String in
            var fields = line.components(separatedBy: ":")
            guard fields.count == 10, fields[9] == seededShell else { return line }
            fields[9] = bootstrapShell
            changed.append(fields[0])
            return fields.joined(separator: ":")
        }
        guard !changed.isEmpty else { return (text, []) }
        return (lines.joined(separator: "\n"), changed)
    }
}
