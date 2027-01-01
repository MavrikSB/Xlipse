// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit
import IcliSystem
import VphonedNative

extension GuestAPI {
    static func executeAppDetail(_ m: AppDetailMethod, _ params: [String: Any]) throws -> [String: Any] {
        switch m {
        case .appsInfo:
            return try appInfo(string(params, "bundle_id"))
        case .appsBinary:
            return try appBinaryInfo(string(params, "bundle_id"))
        case .appsDataDir:
            return try appDataDir(string(params, "bundle_id"))
        case .appsUrlSchemes:
            return try appURLSchemes()
        case .appsHandlers:
            return try appHandlers(string(params, "url"))
        case .appsRegistration:
            return try appRegistration(string(params, "path"))
        case .appsRegister:
            return try registerApp(string(params, "path"))
        case .appsUnregister:
            return try unregisterApp(string(params, "path"), force: true)
        case .appsUnregisterDir:
            return try unregisterAppsInDirectory(string(params, "directory"), force: true)
        case .appsNetworkPolicy:
            return try appNetworkPolicy(string(params, "bundle_id"), repair: bool(params, "repair"))
        case .systemUicache:
            return try refreshAppRegistrations(directory: optionalString(params, "directory"))
        case .systemSystemApps:
            return try systemAppsVisibility(set: params["visible"] as? Bool)
        case .systemRespring:
            return try respring()
        case .systemReboot:
            let userspace = bool(params, "userspace")
            return try requestReboot(userspace: userspace, force: true)
        case .systemShutdown:
            return try requestShutdown()
        }
    }
}

extension GuestAPI {
    static func refreshAppRegistrations(directory: String?) throws -> [String: Any] {
        guard let directory = try directory ?? GuestIrisinInstaller.completedBootstrap().map({ $0.root + "/Applications" })
        else {
            throw GuestAPIError.notFound("No bootstrap environment was found")
        }
        do {
            return try refreshApps(directory: directory)
        } catch let IcliError.commandFailed(output) {
            let names = { (key: String) in
                (output[key] as? [String] ?? []).map { ($0 as NSString).lastPathComponent }.joined(separator: ", ")
            }
            var sentences: [String] = []
            if !names("failed").isEmpty {
                sentences.append("LaunchServices did not register or remove \(names("failed")).")
            }
            if !names("unverified").isEmpty {
                sentences.append("LaunchServices does not list \(names("unverified")) as expected after the refresh.")
            }
            throw GuestAPIError.operationFailed(sentences.joined(separator: " "))
        }
    }
}

extension GuestAPI {
    static func requestShutdown() throws -> [String: Any] {
        guard geteuid() == 0 else { throw GuestAPIError.permission("shutdown requires root") }
        let status = vp_system_halt()
        guard status == 0 else {
            throw GuestAPIError.fromErrno(status, "shutdown request rejected: \(String(cString: strerror(status)))")
        }
        return ["accepted": true, "completion": "the virtual machine stops"]
    }
}
