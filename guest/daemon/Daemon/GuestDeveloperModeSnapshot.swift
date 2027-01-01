// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit
import IcliSystem
import VphonedNative

final class GuestDeveloperModeSnapshot: @unchecked Sendable {
    static let shared = GuestDeveloperModeSnapshot()
    static let maximumAge: TimeInterval = 30

    private let lock = NSLock()
    private var status: [String: Any] = [:]
    private var readAt: Date?
    private var reading = false

    func startOnStartup() {
        refreshIfStale()
    }

    func current() -> [String: Any] {
        refreshIfStale()
        lock.lock()
        defer { lock.unlock() }
        return status
    }

    private func refreshIfStale() {
        lock.lock()
        let stale = readAt.map { Date().timeIntervalSince($0) > Self.maximumAge } ?? true
        guard stale, !reading else {
            lock.unlock()
            return
        }
        reading = true
        lock.unlock()
        DispatchQueue.global(qos: .utility).async {
            let answer = (try? developerModeStatus()) ?? [:]
            self.lock.lock()
            self.status = answer
            self.readAt = Date()
            self.reading = false
            self.lock.unlock()
        }
    }
}
