// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import MachO

enum GuestBootstrapPlatform {
    static func packageArchitecture(layout: String, tvOS: Bool) -> String? {
        switch (layout, tvOS) {
        case ("roothide", false): "iphoneos-arm64e"
        case ("rootless", false): "iphoneos-arm64"
        case ("roothide", true): "appletvos-arm64e"
        default: nil
        }
    }

    static func packageRequiresApp(architecture: String) -> Bool {
        !architecture.hasPrefix("appletvos-")
    }

    static func recommendedSources(managed: [[String: Any]]?, packaged: [[String: Any]]?, majorVersion: Int) -> [String] {
        let list = [managed, packaged].lazy.compactMap(\.self).first { !$0.isEmpty } ?? []
        return list.compactMap { entry in
            guard let source = entry["source"] as? String else { return nil }
            if let minimum = entry["minimumSystemVersion"] as? Int, majorVersion < minimum { return nil }
            if let maximum = entry["maximumSystemVersion"] as? Int, majorVersion > maximum { return nil }
            return source
        }
    }

    static let isTVOS = mainExecutablePlatform() == UInt32(PLATFORM_TVOS)

    static func mainExecutablePlatform() -> UInt32? {
        guard let header = _dyld_get_image_header(0) else { return nil }
        return buildPlatform(UnsafeRawPointer(header))
    }

    static func buildPlatform(_ image: UnsafeRawPointer) -> UInt32? {
        let header = image.load(as: mach_header_64.self)
        guard header.magic == UInt32(MH_MAGIC_64) else { return nil }
        var command = image + MemoryLayout<mach_header_64>.size
        for _ in 0 ..< header.ncmds {
            let load = command.load(as: load_command.self)
            if load.cmd == UInt32(LC_BUILD_VERSION) {
                return command.load(as: build_version_command.self).platform
            }
            command += Int(load.cmdsize)
        }
        return nil
    }
}
