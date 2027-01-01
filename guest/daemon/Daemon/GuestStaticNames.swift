// SPDX-License-Identifier: GPL-3.0-or-later
import dnssd
import Foundation

final class GuestStaticNames: @unchecked Sendable {
    static let shared = GuestStaticNames()

    private struct Entry: Equatable {
        let address: String
        let names: [String]
    }

    private let lock = NSLock()
    private let queue = DispatchQueue(label: "vphoned.static-names")
    private var connection: DNSServiceRef?
    private var entries: [Entry] = []
    private var explicitlyConfigured = false
    private static let savePath = "/var/root/Library/Preferences/com.vphone.vphoned.static-names.plist"

    func describe() -> [String: Any] {
        lock.withLock { ["entries": entries.map { ["address": $0.address, "names": $0.names] }] }
    }

    func set(_ list: [[String: Any]]) throws -> [String: Any] {
        try apply(list, isStartupRestore: false)
    }

    private func apply(_ list: [[String: Any]], isStartupRestore: Bool) throws -> [String: Any] {
        var wanted: [Entry] = []
        for item in list {
            guard let address = item["address"] as? String, Self.ipv4Bytes(address) != nil,
                  let names = item["names"] as? [String], !names.isEmpty,
                  names.allSatisfy({ name in
                      !name.isEmpty && name.allSatisfy { $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-" || $0 == ".") }
                  })
            else {
                throw GuestAPIError.invalidRequest("entries must be [{address, names}] with an IPv4 address and plain host names")
            }
            wanted.append(Entry(address: address, names: names))
        }

        return try lock.withLock {
            if isStartupRestore, explicitlyConfigured {
                return ["entries": entries.map { ["address": $0.address, "names": $0.names] }, "changed": false]
            }
            if !isStartupRestore {
                explicitlyConfigured = true
            }
            guard wanted != entries else {
                return ["entries": list, "changed": false]
            }
            if let connection {
                DNSServiceRefDeallocate(connection)
                self.connection = nil
            }
            entries = []
            guard !wanted.isEmpty else {
                Self.save([])
                return ["entries": [], "changed": true]
            }

            var created: DNSServiceRef?
            var error = DNSServiceCreateConnection(&created)
            guard error == kDNSServiceErr_NoError, let created else {
                throw GuestAPIError.operationFailed("DNSServiceCreateConnection failed (\(error))")
            }
            for entry in wanted {
                var address = Self.ipv4Bytes(entry.address)!
                for name in entry.names {
                    var record: DNSRecordRef?
                    let fullName = name.hasSuffix(".") ? name : name + "."
                    error = DNSServiceRegisterRecord(
                        created, &record, DNSServiceFlags(kDNSServiceFlagsKnownUnique), kDNSServiceInterfaceIndexLocalOnly,
                        fullName, UInt16(kDNSServiceType_A), UInt16(kDNSServiceClass_IN),
                        UInt16(address.count), &address, 120, { _, _, _, _, _ in }, nil,
                    )
                    guard error == kDNSServiceErr_NoError else {
                        DNSServiceRefDeallocate(created)
                        throw GuestAPIError.operationFailed("could not register \(name) (\(error))")
                    }
                }
            }
            DNSServiceSetDispatchQueue(created, queue)
            connection = created
            entries = wanted
            Self.save(list)
            return ["entries": list, "changed": true]
        }
    }

    func restoreOnStartup(attempt: Int = 0) {
        if lock.withLock({ explicitlyConfigured }) { return }
        guard let data = FileManager.default.contents(atPath: Self.savePath),
              let list = (try? PropertyListSerialization.propertyList(from: data, format: nil)) as? [[String: Any]],
              !list.isEmpty
        else { return }
        do {
            _ = try apply(list, isStartupRestore: true)
            NSLog("vphoned: %d static names restored", list.count)
        } catch {
            guard attempt < 60 else {
                NSLog("vphoned: static names not restored: %@", String(describing: error))
                return
            }
            DispatchQueue.global(qos: .utility).asyncAfter(deadline: .now() + 2) {
                self.restoreOnStartup(attempt: attempt + 1)
            }
        }
    }

    private static func save(_ list: [[String: Any]]) {
        if list.isEmpty {
            try? FileManager.default.removeItem(atPath: savePath)
            return
        }
        guard let data = try? PropertyListSerialization.data(fromPropertyList: list, format: .binary, options: 0) else { return }
        try? FileManager.default.createDirectory(atPath: (savePath as NSString).deletingLastPathComponent, withIntermediateDirectories: true)
        FileManager.default.createFile(atPath: savePath, contents: data)
    }

    private static func ipv4Bytes(_ text: String) -> [UInt8]? {
        let parts = text.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 4 else { return nil }
        let bytes = parts.compactMap { UInt8($0) }
        return bytes.count == 4 ? bytes : nil
    }
}
