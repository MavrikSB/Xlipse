// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import VphonedNative

enum GuestDeviceHubControl {
    private final class Pending: @unchecked Sendable {
        var generation = 0
        let wakeLock = NSLock()
        var lastKnownState: Int?
        var lastWakeUptime: TimeInterval = 0
    }

    private static let pending = Pending()
    private static let queue = DispatchQueue(label: "vphoned.devicehub-fold", qos: .userInitiated)
    private static let wake = DispatchQueue(label: "vphoned.devicehub-wake", qos: .userInitiated)
    private static let settle: DispatchTimeInterval = .milliseconds(200)
    private static let orientations: [String: Int32] = [
        "portrait": 1, "portraitUpsideDown": 2, "landscapeLeft": 3, "landscapeRight": 4, "faceUp": 5, "faceDown": 6,
    ]

    static func startOnStartup() {
        guard vp_devicehub_controls_start({ control in handle(control) }) else { return }
        NSLog("vphoned: following DeviceHub's fold controls")
    }

    private static func handle(_ control: [AnyHashable: Any]) {
        let value = control["value"]
        switch control["source"] as? String {
        case "hinge-slider-control":
            guard let angle = (value as? NSNumber)?.doubleValue ?? (value as? String).flatMap(Double.init),
                  angle.isFinite
            else { return }
            let reading = min(max(angle, 0), 180)
            if vp_core_motion_hinge() {
                follow(reading)
                return
            }
            vp_hinge_reading_publish(reading, Int32(GuestAPI.hingeState(for: reading)))
            queue.async {
                pending.generation &+= 1
                let generation = pending.generation
                queue.asyncAfter(deadline: .now() + settle) {
                    guard pending.generation == generation else { return }
                    do {
                        try GuestAPI.foldFromDeviceHub(angle: reading)
                    } catch {
                        NSLog("vphoned: DeviceHub fold to %.0f° failed: %@", reading, "\(error)")
                        if let held = (vp_hinge_get()["angle"] as? NSNumber)?.doubleValue {
                            vp_hinge_reading_publish(held, Int32(GuestAPI.hingeState(for: held)))
                        }
                    }
                }
            }
        case "orientation-picker-control":
            guard let name = value as? String, let orientation = orientations[name] else { return }
            queue.async {
                do {
                    try GuestAPI.orientFromDeviceHub(orientation)
                } catch {
                    NSLog("vphoned: DeviceHub orientation %@ failed: %@", name, "\(error)")
                }
            }
        default:
            break
        }
    }

    private static func follow(_ angle: Double) {
        let nextState = GuestAPI.hingeState(for: angle)
        let shouldWake = pending.wakeLock.withLock { () -> Bool in
            let previousState = pending.lastKnownState
                ?? (vp_hinge_get()["angle"] as? NSNumber).map { GuestAPI.hingeState(for: $0.doubleValue) }
            pending.lastKnownState = nextState
            guard previousState == 1, nextState != 1 else { return false }
            let now = ProcessInfo.processInfo.systemUptime
            guard now - pending.lastWakeUptime >= 0.5 else { return false }
            pending.lastWakeUptime = now
            return true
        }
        if shouldWake {
            wake.async { GuestScreenUnlock.wakeDisplay() }
        }
        _ = vp_hinge_note(angle)
    }
}
