// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation

enum GuestBootstrapProgram {
    enum Lookup: Equatable {
        case noBootstrap
        case notFound(root: String)
        case found(String)
    }

    static func lookup(_ name: String, jbroot: String?) -> Lookup {
        guard let jbroot else { return .noBootstrap }
        let prefix = jbroot == "/" ? "" : jbroot
        for candidate in ["\(prefix)/bin/\(name)", "\(prefix)/usr/bin/\(name)", "\(prefix)/usr/local/bin/\(name)"]
            where access(candidate, X_OK) == 0
        {
            return .found(candidate)
        }
        return .notFound(root: jbroot)
    }
}
