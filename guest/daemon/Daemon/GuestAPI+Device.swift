// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit
import IcliSystem
import VphonedNative

extension GuestAPI {
    private static let rotationLock = NSLock()

    static func iosBuild() -> String { systemBuildVersion ?? "" }

    static func executeDevice(_ m: DeviceMethod, _ params: [String: Any]) throws -> [String: Any] {
        switch m {
        case .deviceInfo:
            var info = try collectDeviceSnapshot()
            info["jailbreak"] = jailbreakInfo()
            info["network"] = networkInfo()
            info["screen"] = activeScreenState(lock: info["lock"] as? [String: Any])
            info["rotation"] = rotationInfo()
            info["brightness"] = brightnessState()
            info["volume"] = volume()
            info["low_power_mode"] = (try? lowPowerMode()) ?? [:]
            info["developer_mode"] = GuestDeveloperModeSnapshot.shared.current()
            info["agent"] = ["binary_hash": binaryHash, "pid": getpid()]
            info["device_name"] = deviceNameInfo()
            info["ios_build"] = iosBuild()
            info["udid"] = effectiveUDID()
            return info
        case .deviceNetwork:
            return networkInfo()
        case .networkIpv4Get:
            return try networkIPv4(interface: optionalString(params, "interface") ?? "en0", set: nil)
        case .networkIpv4Set:
            let updated = try networkIPv4(interface: optionalString(params, "interface") ?? "en0", set: params)
            invalidateNetworkAddressCache()
            return updated
        case .networkResolve:
            let port = (params["port"] as? NSNumber).map(\.intValue)
            let family: Int32 = switch optionalString(params, "family") {
            case "ipv4": AF_INET
            case "ipv6": AF_INET6
            default: AF_UNSPEC
            }
            return try resolveHost(
                string(params, "host"), family: family, port: port,
                firstOnly: params["first_only"] as? Bool ?? false,
                timeout: number(params, "timeout_ms", default: 5000) / 1000,
            )
        case .networkStaticNamesGet:
            return GuestStaticNames.shared.describe()
        case .networkStaticNamesSet:
            return try GuestStaticNames.shared.set(params["entries"] as? [[String: Any]] ?? [])
        case .networkHostnameGet:
            return try networkHostName(set: nil)
        case .networkHostnameSet:
            return try networkHostName(set: .some(params["local_host_name"] as? String))
        case .deviceNameGet:
            return deviceNameState()
        case .deviceNameSet:
            let name = params["name"].flatMap { $0 is NSNull ? nil : $0 }
            guard name == nil || name is String else {
                throw GuestAPIError.invalidRequest("name must be a string or null")
            }
            return try setDeviceName(name as? String)
        case .deviceIoreg:
            return try GuestAPIError.inBandFailure(
                ioregistry(plane: optionalString(params, "plane") ?? "IOService"), as: { .operationFailed($0) },
            )
        case .deviceInputDevices:
            return vp_hid_input_devices()
        case .deviceDisplays:
            return ["displays": vp_display_probe()]
        case .displayModes:
            return vp_display_modes()
        case .displayLayout:
            return vp_display_layout()
        case .displayMetrics:
            return GuestDisplayMetrics.report(from: vp_display_layout())
        case .displayCaptureActive:
            return vp_display_capture_active()
        case .displayExternalStatus:
            return try GuestAPIError.inBandFailure(vp_external_display_status(), as: { .unavailable($0) })
        case .displayExternalDiagnostics:
            return try GuestAPIError.inBandFailure(vp_external_display_diagnostics(), as: { .operationFailed($0) })
        case .displayExternalConfigure:
            guard let enabled = params["enabled"] as? Bool else {
                throw GuestAPIError.invalidRequest("enabled must be a boolean")
            }
            let width = params["width"] as? Int ?? 1920
            let height = params["height"] as? Int ?? 1080
            let result = vp_external_display_configure(enabled, width, height)
            guard result["ok"] as? Bool == true else {
                throw GuestAPIError.operationFailed(
                    result["error"] as? String ?? "External display configuration failed"
                )
            }
            return result
        case .displayExternalFrame:
            var error: NSString?
            guard let data = vp_external_display_frame(&error) else {
                throw GuestAPIError.operationFailed(error as String? ?? "External display capture failed")
            }
            return ["mime_type": "image/jpeg", "data": data.base64EncodedString()]
        case .deviceEnvironment:
            return try environmentReport()
        case .deviceBasebin:
            return try compareBaseBin(bundled: optionalString(params, "archive"))
        case .displayBrightness:
            if params["value"] != nil {
                try setBrightness(requiredNumber(params, "value"))
            }
            return brightnessState()
        case .displayRotation:
            rotationLock.lock()
            defer { rotationLock.unlock() }
            if let orientation = optionalString(params, "orientation"),
               vp_devicehub_is_foldable(),
               vp_hinge_get()["enabled"] as? Bool == true
            {
                return try setFoldableRotation(orientation)
            }
            if let orientation = optionalString(params, "orientation") {
                guard vp_accelerometer_get()["provider_running"] as? Bool == true else {
                    return try setRotationWithoutPose(orientation)
                }
                guard vp_accelerometer_set_orientation(orientation) else {
                    throw GuestAPIError.operationFailed("Could not publish the accelerometer orientation")
                }
                if GuestScreenUnlock.screenIsOff {
                    throw IcliError.unavailable(
                        "The screen is off; the device stays turned and the interface turns to it when the screen comes on.")
                }
                return try setRotation(orientation)
            }
            var rotation = rotationInfo()
            rotation["accelerometer"] = vp_accelerometer_get()
            return rotation
        case .displayOrientation:
            return interfaceOrientation()
        case .displayPosture:
            return try setDevicePose(params)
        case .displayPose:
            return vp_device_pose_get()
        case .displayRotationLock:
            guard let locked = params["locked"] as? Bool else {
                throw GuestAPIError.invalidRequest("locked must be true or false")
            }
            return try setRotationLock(locked)
        case .displayAutoLock:
            return GuestLockScreenIdle.describe()
        case .displayAutoLockSet:
            guard let seconds = (params["seconds"] as? NSNumber)?.intValue else {
                throw GuestAPIError.invalidRequest("seconds must be an integer")
            }
            return try GuestLockScreenIdle.setAutoLockSeconds(seconds)
        case .screenUnlock:
            return try GuestScreenUnlock.unlock(
                passcode: optionalString(params, "passcode"),
                timeout: number(params, "timeout_ms", default: 10000) / 1000,
            )
        case .audioVolume:
            let category = optionalString(params, "category") ?? "Audio/Video"
            if params["value"] != nil {
                return try setVolume(requiredNumber(params, "value"), category: category)
            }
            return ["volume": volume(category), "category": category]
        case .audioState:
            return try audioState()
        case .networkCapture:
            let seconds = number(params, "seconds", default: 5)
            return try capturePackets(
                seconds: seconds,
                interface: optionalString(params, "interface") ?? "en0",
                filter: optionalString(params, "filter"),
            )
        case .securitySslKillswitch:
            return sslKillswitchStatus()
        case .securityCaInstall:
            return try GuestSecurityCADispatch.install(params)
        case .securityCaRemove:
            return try GuestSecurityCADispatch.remove(params)
        case .securityCaList:
            return try GuestSecurityCADispatch.list()
        case .diagnosticsSelfTest:
            return try runSelfTests()
        case .notifyPost:
            let state = try params["state"].map(notificationState)
            return try postDarwinNotification(string(params, "name"), state: state)
        case .notifyState:
            return try darwinNotificationState(string(params, "name"))
        }
    }

    private static func setRotationWithoutPose(_ orientation: String) throws -> [String: Any] {
        let previousInterface = interfaceRotationDegrees()
        do {
            return try setRotation(orientation)
        } catch {
            if let previousInterface {
                _ = try? setRotation(String(previousInterface))
            }
            throw error
        }
    }

    private static func interfaceOrientation() -> [String: Any] {
        var reply: [String: Any] = [
            "degrees": interfaceRotationDegrees().map { $0 as Any } ?? NSNull(),
            "source": "springboard",
        ]
        let accelerometer = vp_accelerometer_get()
        if accelerometer["provider_running"] as? Bool == true,
           let pose = accelerometer["degrees"] as? Int {
            reply["device_degrees"] = pose
        }
        if let angle = settledFoldAngle() {
            reply["fold_angle"] = angle
            reply["screen_off"] = GuestScreenUnlock.panelIsDark
        }
        return reply
    }

    static func settledFoldAngle() -> Double? {
        guard vp_devicehub_is_foldable() else { return nil }
        let hinge = vp_hinge_get()
        guard hinge["enabled"] as? Bool == true else { return nil }
        return (hinge["angle"] as? NSNumber)?.doubleValue
    }

    static let poseHingeStates = ["ambiguous": 0, "closed": 1, "partially-open": 2, "open-flat": 3, "open": 4]
    static let poseOrientations = [
        "ambiguous": 0, "portrait": 1, "upside-down": 2, "landscape-left": 3,
        "landscape-right": 4, "face-up": 5, "face-down": 6,
    ]

    static let poseHingeAngles: [Double] = [0, 0, 100, 180, 180]

    static let posePositions: [String: Double] = ["closed": 0, "book": 100, "open": 180]

    static func setDevicePose(_ params: [String: Any]) throws -> [String: Any] {
        func value(_ key: String, names: [String: Int], range: ClosedRange<Int>, default fallback: Int?) throws -> Int {
            if let name = params[key] as? String {
                guard let value = names[name.lowercased()] else {
                    throw GuestAPIError.invalidRequest(
                        "\(key) must be one of \(names.keys.sorted().joined(separator: ", "))"
                    )
                }
                return value
            }
            if let number = params[key] as? NSNumber, CFGetTypeID(number) != CFBooleanGetTypeID() {
                guard range.contains(number.intValue), Double(number.intValue) == number.doubleValue else {
                    throw GuestAPIError.invalidRequest(
                        "\(key) must be an integer in \(range.lowerBound)...\(range.upperBound)"
                    )
                }
                return number.intValue
            }
            guard params[key] == nil, let fallback else {
                throw GuestAPIError.invalidRequest(
                    "\(key) is required",
                    hint: "Pass \(key) as an integer in \(range.lowerBound)...\(range.upperBound)"
                )
            }
            return fallback
        }

        var angle: Double?
        var sweep = false
        var durationMs = -1.0
        var profile: String?
        if let position = params["position"] {
            let target: Double
            switch position {
            case let name as String:
                guard let named = Self.posePositions[name.lowercased()] else {
                    throw GuestAPIError.invalidRequest("position must be closed, book, open, or a fraction in 0...1")
                }
                target = named
            case let number as NSNumber where CFGetTypeID(number) != CFBooleanGetTypeID():
                let fraction = number.doubleValue
                guard fraction.isFinite, 0 ... 1 ~= fraction else {
                    throw GuestAPIError.invalidRequest("position must be closed, book, open, or a fraction in 0...1")
                }
                target = fraction * 180
            default:
                throw GuestAPIError.invalidRequest("position must be closed, book, open, or a fraction in 0...1")
            }
            angle = target
            sweep = true
            if let requested = params["duration"] as? NSNumber, CFGetTypeID(requested) != CFBooleanGetTypeID() {
                let seconds = requested.doubleValue
                guard seconds.isFinite, 0 ... 10 ~= seconds else {
                    throw GuestAPIError.invalidRequest("duration must be a number of seconds in 0...10")
                }
                durationMs = seconds * 1000
            }
            if let name = params["profile"] as? String {
                profile = name.lowercased()
                guard profile == "continuous" || profile == "fade" else {
                    throw GuestAPIError.invalidRequest("profile must be continuous or fade")
                }
            }
        }

        let hinge = try value("hinge", names: poseHingeStates, range: 0 ... 4, default: angle.map(hingeState(for:)))
        let orientation = try value("orientation", names: poseOrientations, range: 0 ... 6, default: 1)
        let tabletop = try value("tabletop", names: [:], range: 0 ... 10, default: 0)
        if angle == nil {
            angle = Self.poseHingeAngles[hinge]
            if let requested = params["angle"] as? NSNumber, CFGetTypeID(requested) != CFBooleanGetTypeID() {
                guard requested.doubleValue.isFinite, 0 ... 180 ~= requested.doubleValue else {
                    throw GuestAPIError.invalidRequest("angle must be a number in 0...180")
                }
                angle = requested.doubleValue
            }
        }
        let relayed = vp_core_motion_hinge()
        if relayed, orientation == 2 {
            throw GuestAPIError.invalidRequest(
                "the host controls have no upside-down orientation",
                hint: "Use ambiguous, portrait, landscape-left, landscape-right, face-up or face-down"
            )
        }
        foldLock.lock()
        defer { foldLock.unlock() }
        GuestFoldPose.cancelStartupRestore()
        var springBoardSwept = false
        defer { GuestFoldPose.finishExplicitRequest(settledHinge: springBoardSwept ? Int32(hinge) : nil) }
        let published: Bool
        if relayed {
            if let current = vp_hinge_get()["angle"] as? Double,
               hingeState(for: current) == 1,
               hingeState(for: angle!) != 1 {
                GuestScreenUnlock.wakeDisplay()
            }
            published = sweep
                ? vp_hinge_sweep(angle!, durationMs, profile == "fade" ? 1 : 0, Int32(orientation))
                : vp_hinge_set(angle!, Int32(orientation))
            guard published else {
                throw GuestAPIError.operationFailed("The virtual hinge did not take the pose")
            }
        } else {
            if sweep {
                springBoardSwept = try springBoardFold(
                    to: angle!, seconds: durationMs < 0 ? -1 : durationMs / 1000,
                    orientation: params["orientation"] == nil ? 0 : Int32(orientation),
                    profile: profile == "fade" ? 1 : profile == "continuous" ? 2 : 0,
                )
            }
            guard springBoardSwept || vp_device_pose_set(Int32(orientation), Int32(hinge), Int32(tabletop)) else {
                throw GuestAPIError.unavailable("SpringBoardServices has no device pose override on this guest")
            }
            if params["orientation"] != nil { vp_device_orientation_publish(Int32(orientation)) }
            published = sweep && !springBoardSwept
                ? vp_hinge_sweep(angle!, durationMs, profile == "fade" ? 1 : 0, 0)
                : vp_hinge_set(angle!, 0)
        }
        var hingeHID = vp_hinge_get()
        hingeHID["applied"] = published
        var reply: [String: Any] = [
            "hinge": hinge, "orientation": orientation, "tabletop": relayed ? NSNull() : tabletop,
            "angle": angle!, "hinge_hid": hingeHID, "source": relayed ? "coremotion" : "test-automation",
        ]
        if sweep {
            reply["sweep"] = [
                "duration_ms": durationMs,
                "profile": profile ?? (springBoardSwept ? "springboard" : "continuous"),
                "completed": springBoardSwept,
            ]
        }
        return reply
    }

    static let foldLock = NSLock()

    private static func springBoardFold(
        to angle: Double,
        seconds: Double,
        orientation: Int32,
        profile: Int32
    ) throws -> Bool {
        let current = (vp_hinge_get()["angle"] as? NSNumber)?.doubleValue
        let moves = current.map { abs($0 - angle) >= 1 } ?? true
        var ran = false
        if moves { _ = vp_hinge_set(angle, 0) }
        defer { if moves, !ran, let current { _ = vp_hinge_set(current, 0) } }
        let deadline = Date().addingTimeInterval(10 + max(seconds, 0))
        while true {
            let started = Date()
            switch vp_display_swap(angle / 180, seconds, orientation, profile, max(1, deadline.timeIntervalSinceNow)) {
            case -1, 0:
                return false
            default:
                ran = !moves || seconds == 0 || Date().timeIntervalSince(started) >= 0.3
                if ran { return true }
            }
            guard Date() < deadline else {
                throw GuestAPIError.operationFailed("SpringBoard kept refusing the fold; another fold is still running")
            }
            Thread.sleep(forTimeInterval: 0.25)
        }
    }

    private static func setFoldableRotation(_ spec: String) throws -> [String: Any] {
        let degreesByName = [
            "0": 0, "portrait": 0, "90": 90, "landscape-left": 90, "left": 90, "180": 180, "upside-down": 180,
            "portrait-upside-down": 180, "270": 270, "landscape-right": 270, "right": 270,
        ]
        guard let degrees = degreesByName[spec.lowercased()] else {
            throw GuestAPIError.invalidRequest(
                "unknown rotation: \(spec)",
                hint: "Valid rotations: \(degreesByName.keys.sorted().joined(separator: ", "))"
            )
        }
        let pose = vp_device_pose_get()
        guard pose["available"] as? Bool == true, let readHinge = (pose["hinge"] as? NSNumber)?.int32Value,
              let tabletop = (pose["tabletop"] as? NSNumber)?.int32Value
        else { throw GuestAPIError.unavailable("SpringBoard's device pose is unavailable") }
        let hinge = settledFoldAngle().map { Int32(hingeState(for: $0)) } ?? readHinge
        let cover: [Int: Int32] = [0: 1, 90: 4, 180: 2, 270: 3]
        let inner: [Int: Int32] = [0: 3, 90: 1, 180: 4, 270: 2]
        let deviceOrientation = (hinge == 1 ? cover : inner)[degrees]!
        guard hinge != 2 || vp_core_motion_hinge() else {
            throw GuestAPIError.unavailable("A partially open fold does not turn through the device pose.")
        }
        GuestFoldPose.cancelStartupRestore()
        defer { GuestFoldPose.finishExplicitRequest() }
        guard try turn(to: deviceOrientation, hinge: hinge, tabletop: tabletop, reaching: { $0 == degrees }) else {
            throw GuestAPIError.operationFailed("The device did not apply the requested rotation.")
        }
        var info = rotationInfo()
        info["requested"] = degrees
        return info
    }

}
