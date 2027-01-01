// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

public enum VPhoneSignError: Error, Equatable, CustomStringConvertible {
    case notMachO(String)
    case malformed(String)
    case unsupportedSlice(String)
    case noRoom(String)
    case unsupportedEntitlements(String)
    case identityUnreadable(String)
    case signingFailed(String)

    public var description: String {
        switch self {
        case let .notMachO(detail): "not a Mach-O file: \(detail)"
        case let .malformed(detail): "malformed Mach-O: \(detail)"
        case let .unsupportedSlice(detail): "unsupported slice: \(detail)"
        case let .noRoom(detail): "no room for the signature load command: \(detail)"
        case let .unsupportedEntitlements(detail): "unsupported entitlements: \(detail)"
        case let .identityUnreadable(detail): "cannot read the signing identity: \(detail)"
        case let .signingFailed(detail): "signing failed: \(detail)"
        }
    }
}
