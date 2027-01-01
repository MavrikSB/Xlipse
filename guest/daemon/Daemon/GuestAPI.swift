// SPDX-License-Identifier: GPL-3.0-or-later
import CoreLocation
import CryptoKit
import Darwin
import Foundation
import IcliKit
import IcliSystem
import notify
import UIKit
import VphonedNative

enum GuestAPI {
    static let queue = DispatchQueue(
        label: "vphoned.api.operations", qos: .userInitiated,
        attributes: .concurrent,
    )
    static let binaryHash: String = {
        guard let url = Bundle.main.executableURL,
              let data = try? Data(contentsOf: url, options: .mappedIfSafe)
        else { return "unknown" }
        return sha256Hex(data)
    }()

    static let instance = UUID().uuidString

    static func sha256Hex(_ data: Data) -> String {
        SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }

    static func preferredAddress(_ addresses: [String]) -> String? {
        func routableIPv4(_ host: String) -> Bool {
            !host.contains(":") && !host.hasPrefix("127.") && !host.hasPrefix("169.254.")
        }
        let entries = addresses.map { $0.split(separator: " ", maxSplits: 1).map(String.init) }
        let nic = entries.first { $0.count == 2 && $0[0] == "en0" && routableIPv4($0[1]) }?[1]
        let hosts = entries.compactMap(\.last)
        let ipv4 = hosts.filter(routableIPv4)
        let ipv6 = hosts.filter { $0.contains(":") && $0 != "::1" && !$0.contains("%") && !$0.hasPrefix("fe80:") }
        return nic ?? ipv4.first { $0.hasPrefix("192.") } ?? ipv4.first ?? ipv6.first
    }

    static let cachedOSName: String =
        GuestRuntimePlatform.isVisionOS ? "visionOS" : GuestRuntimePlatform.productName

    static let cachedIOSVersion: String = {
        let version = ProcessInfo.processInfo.operatingSystemVersion
        return "\(version.majorVersion).\(version.minorVersion).\(version.patchVersion)"
    }()

    static let cachedMachine: String = GuestVirtualAudioProduct.machine()

    static let cachedVisionOSCapabilities: [String] =
        GuestRuntimePlatform.visionOSCapabilities + scriptCapabilities() + visionOSImmersionCapabilities

    static let cachedIOSPrefixCapabilities: [String] = [
        "touch",
        "touch2",
        "touch_edge",
        "hid",
        "apps",
        "ota_system_apps",
        "url",
        "files",
        "clipboard",
        "location",
        "keychain",
        "keychain_edit",
        "ipa_install",
        "bootstrap_install",
        "bootstrap_packages",
        "bootstrap_uninstall",
        "port_forward",
        "camera",
        "screenshot",
        "device_info",
        "display",
        "display_layout",
        "display_capture_active",
        "display_orientation",
        "display_auto_lock",
        "device_pose",
        "screen_unlock",
        "audio",
        "input_gestures",
        "ui_inspection",
        "processes",
        "services",
        "service_profile",
        "service_kickstart",
        "logs",
        "network_capture",
        "app_details",
        "system_app_removal",
        "system_control",
        "system_shutdown",
        "file_tools",
        "apfs_snapshots",
        "files_app_drop",
        "packages",
        "environment_update",
        "udid_override",
        "setup_skip",
        "setup_settle",
        "network_ipv4",
        "network_hostname",
        "device_name",
        "network_static_names",
        "network_resolve",
        "timezone",
        "clock",
        "audio_host_latency",
        "motion_gyroscope",
        "motion_gyroscope_toggle",
        "cellular_services",
        "motion_attitude",
        "motion_vectors",
        "motion_altimeter",
        "benchmark",
        "methods",
    ]

    static let cachedIOSSuffixCapabilities: [String] =
        (GuestMemoryWarning.installed ? ["memory_warning"] : [])
            + scriptCapabilities() + GuestHomePodDisplay.capabilities
            + GuestHomePodDebug.capabilities + GuestHomeViewDistance.capabilities + GuestCryptex.capabilities

    static let cachedIOSCapabilitiesWithoutPointer: [String] =
        cachedIOSPrefixCapabilities + cachedIOSSuffixCapabilities

    static let cachedIOSCapabilitiesWithPointer: [String] =
        cachedIOSPrefixCapabilities + ["pointer_scroll", "pointer_buttons"] + cachedIOSSuffixCapabilities

    final class HealthCacheState: @unchecked Sendable {
        let lock = NSLock()
        var pointerEnabled: Bool?
        var preferredIP: String?
        var preferredIPUpdatedAt: UInt64 = 0
        var preferredIPGeneration: UInt64 = 0
        var networkNotifyRegistered = false
        var networkNotifyToken: Int32 = -1
    }

    static let healthCache = HealthCacheState()
    static let networkAddressCacheTTL: UInt64 = 15_000_000_000

    static func invalidatePointerCapabilitiesCache() {
        healthCache.lock.withLock { healthCache.pointerEnabled = nil }
    }

    static func invalidateNetworkAddressCache() {
        healthCache.lock.withLock {
            healthCache.preferredIPUpdatedAt = 0
            healthCache.preferredIPGeneration &+= 1
        }
    }

    static func cachedPreferredAddress() -> String {
        let cached: (ip: String?, generation: UInt64) = healthCache.lock.withLock {
            if !healthCache.networkNotifyRegistered {
                healthCache.networkNotifyRegistered = true
                if notify_register_check(
                    "com.apple.system.config.network_change",
                    &healthCache.networkNotifyToken
                ) != 0 {
                    healthCache.networkNotifyToken = -1
                }
            }
            var changed: Int32 = 0
            if healthCache.networkNotifyToken >= 0 {
                notify_check(healthCache.networkNotifyToken, &changed)
            }
            let now = DispatchTime.now().uptimeNanoseconds
            if changed == 0,
               let ip = healthCache.preferredIP,
               healthCache.preferredIPUpdatedAt > 0,
               now >= healthCache.preferredIPUpdatedAt,
               now - healthCache.preferredIPUpdatedAt < networkAddressCacheTTL
            {
                return (ip, healthCache.preferredIPGeneration)
            }
            return (nil, healthCache.preferredIPGeneration)
        }
        if let ip = cached.ip {
            return ip
        }
        let resolved = preferredAddress(networkInfo()["addresses"] as? [String] ?? []) ?? ""
        let stamped = DispatchTime.now().uptimeNanoseconds
        healthCache.lock.withLock {
            if healthCache.preferredIPGeneration == cached.generation {
                healthCache.preferredIP = resolved
                healthCache.preferredIPUpdatedAt = stamped
            }
        }
        return resolved
    }

    static func health() -> [String: Any] {
        let ip = cachedPreferredAddress()
        let capabilities = GuestRuntimePlatform.isVisionOS
            ? cachedVisionOSCapabilities
            : (hasPointerCapabilities() ? cachedIOSCapabilitiesWithPointer : cachedIOSCapabilitiesWithoutPointer)
        return [
            "name": "vphoned",
            "api_version": 1,
            "status": "ok",
            "os": cachedOSName,
            "binary_hash": binaryHash,
            "instance": instance,
            "ios": cachedIOSVersion,
            "ip": ip,
            "setup_pending": GuestRuntimePlatform.isVisionOS ? false : setupAssistantPending(),
            "mobilegestalt_restart_pending": GuestMobileGestaltCache.restartPending(),
            "capabilities": capabilities,
        ]
    }

    static func hasPointerCapabilities() -> Bool {
        if cachedMachine.hasPrefix("iPad") { return true }
        guard cachedMachine.hasPrefix("iPhone") else { return false }
        if let cached = healthCache.lock.withLock({ healthCache.pointerEnabled }) {
            return cached
        }
        let enabled: Bool
        if let preference = try? readPreference(domain: "com.vphone.vphoned", key: "iPhonePointerEnabled"),
           preference["type"] as? String == "bool",
           preference["value"] as? Bool == true
        {
            enabled = true
        } else {
            enabled = false
        }
        healthCache.lock.withLock { healthCache.pointerEnabled = enabled }
        return enabled
    }

    static func execute(method: String, params: [String: Any]) throws -> [String: Any] {
        try GuestMethodArea.dispatch(areas, method: method, params: params, observer: { try liveObservation() })
    }

    static func sizedScreenshot(_ options: GuestScreenshotSizing.Options) throws -> [String: Any] {
        let screen = screenInfo()
        guard let pointWidth = (screen["width"] as? NSNumber)?.doubleValue,
              let pointHeight = (screen["height"] as? NSNumber)?.doubleValue,
              pointWidth > 0, pointHeight > 0
        else {
            throw GuestAPIError.operationFailed("screenshot failed: the screen size is unknown")
        }
        var capture: [String: Any]
        do { capture = try takeScreenshot(base64: options.isEmpty, nativeResolution: true) } catch {
            throw GuestAPIError.operationFailed("screenshot capture failed: \(error)")
        }
        if !options.isEmpty {
            guard let path = capture["path"] as? String else {
                throw GuestAPIError.operationFailed("screenshot capture failed: no scratch file")
            }
            defer { try? FileManager.default.removeItem(atPath: path) }
            do { capture["jpeg"] = try Data(contentsOf: URL(fileURLWithPath: path)) } catch {
                throw GuestAPIError.operationFailed("screenshot read failed: \(error.localizedDescription)")
            }
        }
        return try GuestScreenshotSizing.reply(
            capture: capture,
            options: options,
            pointSize: (Double(pointWidth), Double(pointHeight)),
        )
    }

    static func listedApps() throws -> [[String: Any]] {
        try (listApps()["apps"] as? [[String: Any]] ?? []).filter {
            !(($0["bundle_id"] as? String) ?? "").isEmpty
        }
    }

    static func jailbreakInfo() -> [String: Any] {
        func isDirectory(_ path: String) -> Bool {
            var directory: ObjCBool = false
            return FileManager.default.fileExists(atPath: path, isDirectory: &directory) && directory.boolValue
        }

        if let installation = try? GuestIrisinInstaller.completedBootstrap(), isDirectory(installation.root) {
            return ["layout": installation.layout, "jbroot": installation.root, "source": "vphoned bootstrap"]
        }

        if let hook = dlopen("systemhook.dylib", RTLD_NOLOAD) {
            defer { dlclose(hook) }
            if let symbol = dlsym(hook, "get_jbroot") {
                typealias GetRoot = @convention(c) () -> UnsafePointer<CChar>?
                if let prefix = unsafeBitCast(symbol, to: GetRoot.self)() {
                    let path = String(cString: prefix)
                    if path.hasPrefix("/"), path != "/", isDirectory(path) {
                        return ["layout": "roothide", "jbroot": path, "source": "systemhook"]
                    }
                }
            }
        }

        let root = JailbreakRoot.current
        if let layout = root.layout, layout != .rootful, isDirectory(root.jbroot) {
            return ["layout": layout.rawValue, "jbroot": root.jbroot, "source": root.source]
        }
        if isDirectory("/var/jb") {
            return ["layout": "rootless", "jbroot": "/var/jb", "source": "filesystem /var/jb"]
        }
        var rootMount = statfs()
        if statfs("/", &rootMount) == 0, rootMount.f_flags & UInt32(MNT_RDONLY) == 0 {
            return ["layout": "rootful", "jbroot": "/", "source": "root mount"]
        }
        return ["layout": NSNull(), "jbroot": NSNull(), "source": "not detected"]
    }

    static func string(_ params: [String: Any], _ key: String) throws -> String {
        guard let value = params[key] as? String, !value.isEmpty else {
            throw GuestAPIError.invalidRequest("\(key) is required", hint: "Pass \(key) as a non-empty string")
        }
        return value
    }

    static func integer(_ params: [String: Any], _ key: String) throws -> Int {
        guard let value = params[key] as? NSNumber else {
            throw GuestAPIError.invalidRequest("\(key) must be an integer")
        }
        return value.intValue
    }

    static func number(_ params: [String: Any], _ key: String, default fallback: Double = .nan) -> Double {
        if let value = params[key] as? NSNumber {
            return value.doubleValue
        }
        if let value = params[key] as? String, let number = Double(value) {
            return number
        }
        return fallback
    }

    static func optionalString(_ params: [String: Any], _ key: String) -> String? {
        guard let value = params[key] as? String, !value.isEmpty else { return nil }
        return value
    }

    static func bool(_ params: [String: Any], _ key: String, default fallback: Bool = false) -> Bool {
        GuestMethodArea.flag(params, key, default: fallback)
    }

    static func requiredNumber(_ params: [String: Any], _ key: String) throws -> Double {
        let value = number(params, key)
        guard value.isFinite else { throw GuestAPIError.invalidRequest("\(key) must be a number") }
        return value
    }

    static func touchPhaseCode(_ phase: TouchPhase) -> Int32 {
        switch phase {
        case .down: 0
        case .move: 1
        case .up: 3
        }
    }

    static let schemeApprovalDomain = "com.apple.launchservices.schemeapproval"
    static let schemeApprovalPrefix = "/private/var/root/Library/Caches/vphoned-->"

    static func isPromptExempt(_ bundleID: String) -> Bool {
        guard let cls = NSClassFromString("LSApplicationRecord"),
              let allocated = (cls as AnyObject).perform(NSSelectorFromString("alloc"))?.takeUnretainedValue()
        else { return false }
        let selector = NSSelectorFromString("initWithBundleIdentifier:allowPlaceholder:error:")
        guard allocated.responds(to: selector) else { return false }
        typealias Init = @convention(c) (
            AnyObject, Selector, NSString, Bool, UnsafeMutablePointer<NSError?>?
        ) -> Unmanaged<AnyObject>?
        let imp = unsafeBitCast(class_getMethodImplementation(type(of: allocated), selector), to: Init.self)
        var error: NSError?
        guard let record = imp(
            allocated, selector, bundleID as NSString, false, &error
        )?.takeRetainedValue() as? NSObject,
              error == nil
        else { return false }
        return record.value(forKey: "isAppleInternal") as? Bool ?? false
    }

    static func openURLChecked(_ url: String, bundleID: String?, approve: Bool) throws -> [String: Any] {
        guard let bundleID else { return try openAppURL(url, bundleID: nil) }
        guard let scheme = URL(string: url)?.scheme, !scheme.isEmpty else {
            throw GuestAPIError.invalidRequest(
                "url needs a scheme when bundle_id is given: \(url)",
                hint: "Pass a full URL such as https://example.com/ or amazon://",
            )
        }
        let key = schemeApprovalPrefix + scheme
        if !isPromptExempt(bundleID) {
            if approve {
                _ = try writePreference(domain: schemeApprovalDomain, key: key, value: .string(bundleID))
            } else if (try? readPreference(domain: schemeApprovalDomain, key: key))?["value"] as? String != bundleID {
                DispatchQueue.global().async { _ = try? openAppURL(url, bundleID: bundleID) }
                return ["url": url, "bundle_id": bundleID, "msg": "You must tap Open on the phone"]
            }
        }
        return try openAppURL(url, bundleID: bundleID).merging(["msg": "URL launched"]) { $1 }
    }
}
