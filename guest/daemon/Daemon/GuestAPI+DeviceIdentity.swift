// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import VphonedNative

extension GuestAPI {
    static let udidConfigPaths = ["/var/db/vphone/misfix.plist", "/usr/lib/libmisfix.plist"]
    static let udidConfigKey = "UniqueDeviceID"

    static let udidHookedDaemons = ["misagent", "installd", "lockdownd", "remoted"]

    static func executeDeviceIdentity(_ m: DeviceIdentityMethod, _ params: [String: Any]) throws -> [String: Any] {
        switch m {
        case .udidGet:
            udidState()
        case .udidSet:
            try applyUDID(string(params, "udid"))
        case .udidClear:
            try applyUDID(nil)
        }
    }

    private static func applyUDID(_ udid: String?) throws -> [String: Any] {
        try writeUDIDConfiguration(udid)
        var state = udidState()
        guard state["path"] as? String == udidConfigPaths[0], state["udid"] as? String == udid else {
            throw GuestAPIError.operationFailed("\(udidConfigPaths[0]) did not read back as written")
        }
        state["restarted_pids"] = udidHookedDaemons.flatMap { stopProcesses(named: $0, signal: SIGKILL) }
        let usb = try applyUSBSerial(udid, reenumerate: true)
        state["usb_serial"] = usb.serial
        state["usb_reenumerated"] = usb.changed
        return state
    }

    @discardableResult
    static func applyUSBSerial(_ udid: String?, reenumerate: Bool = false) throws -> (serial: String, changed: Bool) {
        let serial: String
        if let udid {
            serial = udid.replacingOccurrences(of: "-", with: "")
        } else {
            guard let own = vp_usb_own_serial() else {
                throw GuestAPIError.operationFailed("/chosen has no chip-id or unique-chip-id")
            }
            serial = String(cString: own)
            free(own)
        }
        var changed = false
        if let error = vp_usb_set_serial(serial, reenumerate, &changed) {
            defer { free(error) }
            throw GuestAPIError.operationFailed(String(cString: error))
        }
        return (serial, changed)
    }

    static func restoreUSBSerialOnStartup(attempt: Int = 0) {
        guard let udid = udidState()["udid"] as? String else { return }
        do {
            let usb = try applyUSBSerial(udid)
            NSLog("vphoned: USB serial %@ after %d retries", usb.serial, attempt)
        } catch {
            guard attempt < 150 else {
                NSLog("vphoned: USB serial not set: %@", String(describing: error))
                return
            }
            DispatchQueue.global(qos: .utility).asyncAfter(deadline: .now() + 2) {
                restoreUSBSerialOnStartup(attempt: attempt + 1)
            }
        }
    }

    private static func udidState() -> [String: Any] {
        guard let path = udidConfigPaths.first(where: { access($0, F_OK) == 0 }) else {
            return ["udid": NSNull(), "path": NSNull()]
        }
        let udid = (readUDIDConfiguration(path)?[udidConfigKey] as? String).flatMap { $0.isEmpty ? nil : $0 }
        return ["udid": udid ?? NSNull(), "path": path]
    }

    static func effectiveUDID() -> String {
        if let override = udidState()["udid"] as? String { return override }
        guard let own = vp_usb_own_serial() else { return "" }
        defer { free(own) }
        let serial = String(cString: own)
        return "\(serial.prefix(8))-\(serial.dropFirst(8))"
    }

    private static func readUDIDConfiguration(_ path: String) -> [String: Any]? {
        guard let data = FileManager.default.contents(atPath: path) else { return nil }
        return try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
    }

    private static func writeUDIDConfiguration(_ udid: String?) throws {
        guard let path = udidConfigPaths.first else { return }
        let directory = (path as NSString).deletingLastPathComponent
        do {
            try FileManager.default.createDirectory(
                atPath: directory,
                withIntermediateDirectories: true,
                attributes: [.posixPermissions: 0o755],
            )
        } catch {
            throw GuestAPIError.operationFailed("Could not create \(directory): \(error.localizedDescription)")
        }
        var configuration = readUDIDConfiguration(path) ?? [:]
        configuration[udidConfigKey] = udid
        do {
            let data = try PropertyListSerialization.data(fromPropertyList: configuration, format: .binary, options: 0)
            try data.write(to: URL(fileURLWithPath: path), options: .atomic)
        } catch {
            throw GuestAPIError.operationFailed("Could not write \(path): \(error.localizedDescription)")
        }
        chmod(path, 0o644)
    }
}
