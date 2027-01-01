// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import VphonedNative

enum GuestMobileGestaltCache {
    static let cachePath =
        "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist"
    private static let preboot = "/private/preboot"
    private static let dropMarker = "/var/root/Library/Caches/com.vphone.vphoned.mobilegestalt-dropped"
    static let currentBootSessionUUID: String? = bootSession()

    private final class State: @unchecked Sendable {
        let lock = NSLock()
        var restartPending: Bool?
    }

    private static let state = State()

    static func dropIfStaleOnStartup() {
        guard let cache = modificationTime(cachePath) else { return }
        let trees = (try? FileManager.default.contentsOfDirectory(atPath: preboot))?
            .map { "\(preboot)/\($0)/usr/standalone/firmware/devicetree.img4" }
            .filter { modificationTime($0) != nil } ?? []
        guard trees.count == 1, let tree = modificationTime(trees[0]) else {
            NSLog("vphoned: MobileGestalt cache: found %ld device trees in %@, left the cache alone", trees.count, preboot)
            return
        }
        guard isEarlier(cache, than: tree) else { return }
        guard unlink(cachePath) == 0 || errno == ENOENT else {
            NSLog("vphoned: MobileGestalt cache: cannot remove %@: %@", cachePath, String(cString: strerror(errno)))
            return
        }
        markRestartPending()
        NSLog("vphoned: MobileGestalt cache predates the device tree, removed it; a restart makes the new answers take effect")
    }

    private static let alwaysOnDisplayMarker = "vphone-always-on-display"

    static func presentAlwaysOnDisplayOnStartup() {
        guard vp_device_tree_has_property("IODeviceTree:/product", alwaysOnDisplayMarker) else { return }
        DispatchQueue.global(qos: .utility).async {
            for _ in 0 ..< 120 {
                if presentAlwaysOnDisplay() { return }
                sleep(5)
            }
            NSLog("vphoned: MobileGestalt cache: none written in 10 minutes, Always On Display not offered")
        }
    }

    private static func presentAlwaysOnDisplay() -> Bool {
        guard let cache = FileManager.default.contents(atPath: cachePath) else { return false }
        let data: Data
        switch GuestMobileGestaltAnswers.answeringYes(GuestMobileGestaltAnswers.alwaysOnDisplay, in: cache) {
        case .unreadable: return false
        case .present: return true
        case let .updated(updated): data = updated
        }
        var status = stat()
        guard lstat(cachePath, &status) == 0 else { return false }
        let temporary = cachePath + ".vphoned"
        guard (try? data.write(to: URL(fileURLWithPath: temporary))) != nil,
              chown(temporary, status.st_uid, status.st_gid) == 0,
              chmod(temporary, status.st_mode & 0o7777) == 0,
              rename(temporary, cachePath) == 0
        else {
            NSLog("vphoned: MobileGestalt cache: cannot add the Always On display answers: %@", String(cString: strerror(errno)))
            unlink(temporary)
            return true
        }
        markRestartPending()
        NSLog("vphoned: MobileGestalt cache: answered the Always On display yes; a restart offers it in Settings")
        return true
    }

    private static func markRestartPending() {
        if let session = currentBootSessionUUID,
           (try? Data(session.utf8).write(to: URL(fileURLWithPath: dropMarker), options: .atomic)) != nil
        {
            state.lock.withLock { state.restartPending = true }
        }
    }

    static func restartPending() -> Bool {
        state.lock.withLock {
            if let cached = state.restartPending {
                return cached
            }
            let pending: Bool
            if let session = currentBootSessionUUID,
               let marker = FileManager.default.contents(atPath: dropMarker)
            {
                pending = String(decoding: marker, as: UTF8.self) == session
            } else {
                pending = false
            }
            state.restartPending = pending
            return pending
        }
    }

    private static func modificationTime(_ path: String) -> timespec? {
        var status = stat()
        guard lstat(path, &status) == 0, status.st_mode & S_IFMT == S_IFREG else { return nil }
        return status.st_mtimespec
    }

    private static func isEarlier(_ a: timespec, than b: timespec) -> Bool {
        a.tv_sec != b.tv_sec ? a.tv_sec < b.tv_sec : a.tv_nsec < b.tv_nsec
    }

    private static func bootSession() -> String? {
        var buffer = [UInt8](repeating: 0, count: 64)
        var size = buffer.count
        guard sysctlbyname("kern.bootsessionuuid", &buffer, &size, nil, 0) == 0 else { return nil }
        return String(decoding: buffer.prefix { $0 != 0 }, as: UTF8.self)
    }
}
