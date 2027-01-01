// SPDX-License-Identifier: GPL-3.0-or-later
import CoreLocation
import Darwin
import Foundation
import IcliKit

final class GuestLocationdWatchdog: @unchecked Sendable {
    static let shared = GuestLocationdWatchdog()

    private static let executable = "/usr/libexec/locationd"
    private static let timeout: DispatchTimeInterval = .seconds(10)
    private static let startupInterval: DispatchTimeInterval = .seconds(15)
    private static let startupPeriod: TimeInterval = 300
    private static let interval: DispatchTimeInterval = .seconds(60)
    private static let maxRestarts = 20

    private let queue = DispatchQueue(label: "vphoned.locationd-watchdog", qos: .utility)
    private let probeQueue = DispatchQueue(label: "vphoned.locationd-probe", qos: .utility)
    private let started = Date()
    private var restarts = 0

    func startOnStartup() {
        queue.asyncAfter(deadline: .now() + Self.startupInterval) { self.check() }
    }

    private func check() {
        let answered = DispatchSemaphore(value: 0)
        probeQueue.async {
            _ = CLLocationManager.locationServicesEnabled()
            answered.signal()
        }
        var restarted = false
        if answered.wait(timeout: .now() + Self.timeout) == .timedOut {
            restarted = restartLocationd()
            _ = answered.wait(timeout: .now() + Self.timeout)
        }
        let next: DispatchTimeInterval = if restarted {
            .seconds(1)
        } else if Date().timeIntervalSince(started) < Self.startupPeriod {
            Self.startupInterval
        } else {
            Self.interval
        }
        queue.asyncAfter(deadline: .now() + next) { self.check() }
    }

    private func restartLocationd() -> Bool {
        let rows = (try? listProcesses(filter: "locationd"))?["processes"] as? [[String: Any]] ?? []
        guard let pid = rows.first(where: { $0["executable"] as? String == Self.executable })?["pid"] as? Int else {
            NSLog("vphoned: locationd watchdog: no answer, and no locationd is running")
            return false
        }
        guard restarts < Self.maxRestarts else {
            NSLog("vphoned: locationd watchdog: locationd %d does not answer; restarted %d times already, leaving it", pid, restarts)
            return false
        }
        restarts += 1
        guard kill(pid_t(pid), SIGKILL) == 0 else {
            NSLog("vphoned: locationd watchdog: kill(%d): %@", pid, String(cString: strerror(errno)))
            return false
        }
        NSLog("vphoned: locationd watchdog: locationd %d did not answer, killed it (restart %d)", pid, restarts)
        return true
    }
}
