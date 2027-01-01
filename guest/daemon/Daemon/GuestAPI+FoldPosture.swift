// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit
import IcliSystem
import VphonedNative

extension GuestAPI {
    static func foldFromDeviceHub(angle: Double) throws {
        _ = try setDevicePose(["position": NSNumber(value: min(max(angle, 0), 180) / 180)])
    }

    static func orientFromDeviceHub(_ deviceOrientation: Int32) throws {
        foldLock.lock()
        defer { foldLock.unlock() }
        GuestFoldPose.cancelStartupRestore()
        defer { GuestFoldPose.finishExplicitRequest() }
        let hinge = settledFoldAngle().map { Int32(hingeState(for: $0)) } ??
            (vp_device_pose_get()["hinge"] as? NSNumber)?.int32Value ?? 1
        guard hinge != 2 || vp_core_motion_hinge() else {
            throw GuestAPIError.unavailable("a partially open fold does not turn through the pose override")
        }
        let before = interfaceRotationDegrees()
        guard try turn(to: deviceOrientation, hinge: hinge, tabletop: 0, reaching: { $0 != before }) else {
            throw GuestAPIError.operationFailed("SpringBoard did not turn the interface")
        }
    }

    static func turn(to deviceOrientation: Int32, hinge: Int32, tabletop: Int32,
                             reaching turned: (Int?) -> Bool) throws -> Bool {
        let relayed = vp_core_motion_hinge()
        if relayed, deviceOrientation == 2 {
            throw GuestAPIError.invalidRequest(
                "the host controls have no upside-down orientation",
                hint: "Use ambiguous, portrait, landscape-left, landscape-right, face-up or face-down"
            )
        }
        let previous = (vp_device_pose_get()["device_orientation"] as? NSNumber)?.int32Value
        if relayed {
            guard let angle = settledFoldAngle(), vp_hinge_set(angle, deviceOrientation) else {
                throw GuestAPIError.operationFailed("The virtual hinge did not take the orientation")
            }
        } else {
            guard vp_device_pose_set(deviceOrientation, hinge, tabletop) else {
                throw GuestAPIError.operationFailed("SpringBoard refused the device pose")
            }
        }
        for _ in 0 ..< 30 where !turned(interfaceRotationDegrees()) {
            usleep(100_000)
        }
        guard turned(interfaceRotationDegrees()) else {
            if !relayed, let previous, (1 ... 6).contains(previous), previous != deviceOrientation {
                _ = vp_device_pose_set(previous, hinge, tabletop)
            }
            return false
        }
        if !relayed { vp_device_orientation_publish(deviceOrientation) }
        return true
    }

    static func hingeState(for angle: Double) -> Int {
        if angle < 5 { return 1 }
        if angle >= 170 { return 3 }
        return 2
    }

    static func brightnessState() -> [String: Any] {
        ["value": brightness(), "auto": autoBrightness().map { $0 as Any } ?? NSNull()]
    }

    static func notificationState(_ value: Any) throws -> UInt64 {
        let number = (value as? NSNumber).flatMap { CFGetTypeID($0) == CFBooleanGetTypeID() ? nil : $0 }
        let text = (value as? String) ?? number?.stringValue
        guard let text, let state = UInt64(text) else {
            throw GuestAPIError.invalidRequest("state must be an unsigned 64-bit integer")
        }
        return state
    }
}
