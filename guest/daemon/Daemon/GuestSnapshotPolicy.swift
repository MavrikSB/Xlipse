// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation

enum GuestSnapshotPolicy {
    static let deletablePrefix = "orig-fs.disabled.rn-"
    static let defaultMount = "/"

    enum Selection: Equatable {
        case name(String)
        case prefix(String)

        static func make(name: String?, prefix: String?) throws(GuestSnapshotPolicyError) -> Selection {
            switch (name, prefix) {
            case (.some, .some):
                throw .invalidRequest("Pass name or prefix, not both")
            case let (.some(name), nil):
                guard name.hasPrefix(deletablePrefix), name.count > deletablePrefix.count else {
                    throw .refused(name)
                }
                guard !name.contains("/") else { throw .invalidRequest("\(name) is not a snapshot name") }
                return .name(name)
            case let (nil, .some(prefix)):
                guard prefix.hasPrefix(deletablePrefix) else { throw .refused(prefix + "*") }
                return .prefix(prefix)
            case (nil, nil):
                return .prefix(deletablePrefix)
            }
        }

        func matches(_ snapshot: String) -> Bool {
            guard snapshot.hasPrefix(GuestSnapshotPolicy.deletablePrefix) else { return false }
            switch self {
            case let .name(name): return snapshot == name
            case let .prefix(prefix): return snapshot.hasPrefix(prefix)
            }
        }

        func targets(in snapshots: [String]) -> [String] {
            switch self {
            case let .name(name): matches(name) ? [name] : []
            case .prefix: snapshots.filter(matches)
            }
        }
    }

    static func validateMount(_ mount: String) throws(GuestSnapshotPolicyError) {
        guard mount.hasPrefix("/"),
              !mount.split(separator: "/").contains(where: { $0 == "." || $0 == ".." })
        else {
            throw .invalidRequest("mount must be an absolute path: \(mount)")
        }
    }

    enum Failure: String, Equatable {
        case alreadyDeleted = "already_deleted"
        case notPermitted = "not_permitted"
        case busy
        case invalidRequest = "invalid_request"
        case failed

        init(errno code: Int32) {
            switch code {
            case ENOENT: self = .alreadyDeleted
            case EPERM, EACCES: self = .notPermitted
            case EBUSY: self = .busy
            case EINVAL, ENOTSUP: self = .invalidRequest
            default: self = .failed
            }
        }

        var retryable: Bool {
            self == .busy
        }
    }

    static func message(_ failure: Failure, errno code: Int32, operation: String) -> String {
        let reason = String(cString: strerror(code))
        return switch failure {
        case .alreadyDeleted:
            "\(operation): the snapshot no longer exists (\(reason))"
        case .notPermitted:
            "\(operation): \(reason). vphoned must run as root and carry com.apple.private.vfs.snapshot (com.apple.developer.vfs.snapshot alone is refused)"
        case .busy:
            "\(operation): \(reason). The snapshot is mounted or APFS is still merging an earlier deletion; retry later"
        case .invalidRequest:
            "\(operation): \(reason). The volume is not APFS, or the kernel will not delete this snapshot"
        case .failed:
            "\(operation): \(reason) (errno \(code))"
        }
    }
}

enum GuestSnapshotPolicyError: Error, Equatable, CustomStringConvertible {
    case invalidRequest(String)
    case refused(String)

    var description: String {
        switch self {
        case let .invalidRequest(message):
            message
        case let .refused(name):
            "Refusing to delete \(name): only \(GuestSnapshotPolicy.deletablePrefix)* snapshots, "
                + "which CFW install leaves behind, may be deleted"
        }
    }
}
