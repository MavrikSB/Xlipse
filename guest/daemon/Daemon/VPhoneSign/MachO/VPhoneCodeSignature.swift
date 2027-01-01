// SPDX-License-Identifier: GPL-3.0-or-later
import CryptoKit
import Foundation

struct VPhoneCodeSignature {
    enum Digest: Equatable {
        case sha1, sha256

        var size: Int {
            self == .sha1 ? 20 : 32
        }

        var type: UInt8 {
            self == .sha1 ? 1 : 2
        }

        func hash(_ data: Data) -> Data {
            self == .sha1 ? Data(Insecure.SHA1.hash(data: data)) : Data(SHA256.hash(data: data))
        }
    }

    var identifier: String
    var teamIdentifier = ""
    var requirementsBlob = Data()
    var entitlements: (xml: Data, der: Data)?
    var infoPlist: Data?
    var executableSegmentFlags: UInt64 = 0
    var flags: UInt32 = 0
    var digests: [Digest] = [.sha1, .sha256]
    var cmsReservation: Int?

    private static let pageShift = 12
    private static let pageSize = 1 << pageShift
    private static let directoryHeader = 8 + 80

    func allocation(codeLimit: Int) -> Int {
        let pages = (codeLimit + Self.pageSize - 1) / Self.pageSize
        let special = specialSlots

        var total = 12
        total += 8 + requirementsBlob.count
        if let entitlements {
            total += 8 + 8 + entitlements.xml.count
            total += 8 + 8 + entitlements.der.count
        }
        var directory = 8 + Self.directoryHeader + identifier.utf8.count + 1
        if !teamIdentifier.isEmpty {
            directory += teamIdentifier.utf8.count + 1
        }
        for digest in digests {
            total = (total + directory + (special + pages) * digest.size).aligned(to: 16)
        }
        if let cmsReservation {
            total += 8 + 8 + cmsReservation
        }
        return total
    }

    private var specialSlots: Int {
        entitlements == nil ? 2 : 7
    }

    func blob(
        code: Data,
        codeLimit: Int,
        executable: (base: UInt64, limit: UInt64),
        cms: ((_ primary: Data, _ cdHashes: [Data]) throws -> Data)? = nil,
    ) throws -> Data {
        var blobs: [(slot: UInt32, bytes: Data)] = [(2, requirementsBlob)]
        if let entitlements {
            blobs.append((5, Self.wrapped(0xFADE_7171, entitlements.xml)))
            blobs.append((7, Self.wrapped(0xFADE_7172, entitlements.der)))
        }

        var directories: [Data] = []
        for (index, digest) in digests.enumerated() {
            let directory = directory(
                digest: digest,
                code: code,
                codeLimit: codeLimit,
                executable: executable,
                blobs: blobs,
            )
            directories.append(directory)
            blobs.append((index == 0 ? 0 : 0x1000 + UInt32(index) - 1, directory))
        }

        if let cms, let primary = directories.first {
            let cdHashes = zip(digests, directories).map { $0.hash($1) }
            try blobs.append((0x10000, Self.wrapped(0xFADE_0B01, cms(primary, cdHashes))))
        }

        blobs.sort { $0.slot < $1.slot }
        var superBlob = Data()
        superBlob.appendBigEndian(0xFADE_0CC0 as UInt32)
        superBlob.appendBigEndian(UInt32(12 + 8 * blobs.count + blobs.reduce(0) { $0 + $1.bytes.count }))
        superBlob.appendBigEndian(UInt32(blobs.count))
        var offset = 12 + 8 * blobs.count
        for blob in blobs {
            superBlob.appendBigEndian(blob.slot)
            superBlob.appendBigEndian(UInt32(offset))
            offset += blob.bytes.count
        }
        return blobs.reduce(superBlob) { $0 + $1.bytes }
    }

    private func directory(
        digest: Digest,
        code: Data,
        codeLimit: Int,
        executable: (base: UInt64, limit: UInt64),
        blobs: [(slot: UInt32, bytes: Data)],
    ) -> Data {
        let identifierBytes = Data(identifier.utf8) + [0]
        let teamBytes = teamIdentifier.isEmpty ? Data() : Data(teamIdentifier.utf8) + [0]
        let special = specialSlots
        let pages = (codeLimit + Self.pageSize - 1) / Self.pageSize
        let size = Self.directoryHeader + identifierBytes.count + teamBytes.count
            + (special + pages) * digest.size

        var directory = Data()
        directory.appendBigEndian(0xFADE_0C02 as UInt32)
        directory.appendBigEndian(UInt32(size))
        directory.appendBigEndian(0x0002_0400 as UInt32)
        directory.appendBigEndian(flags)
        directory.appendBigEndian(UInt32(
            Self.directoryHeader + identifierBytes.count + teamBytes.count + special * digest.size,
        ))
        directory.appendBigEndian(UInt32(Self.directoryHeader))
        directory.appendBigEndian(UInt32(special))
        directory.appendBigEndian(UInt32(pages))
        directory.appendBigEndian(UInt32(codeLimit))
        directory.append(contentsOf: [UInt8(digest.size), digest.type, 0, UInt8(Self.pageShift)])
        directory.appendBigEndian(0 as UInt32)
        directory.appendBigEndian(0 as UInt32)
        directory.appendBigEndian(teamBytes.isEmpty
            ? 0
            : UInt32(Self.directoryHeader + identifierBytes.count))
        directory.appendBigEndian(0 as UInt32)
        directory.appendBigEndian(0 as UInt64)
        directory.appendBigEndian(executable.base)
        directory.appendBigEndian(executable.limit)
        directory.appendBigEndian(executableSegmentFlags)
        directory.append(identifierBytes)
        directory.append(teamBytes)

        for slot in (1 ... special).reversed() {
            let hashed = slot == 1 ? infoPlist : blobs.first { $0.slot == UInt32(slot) }?.bytes
            directory.append(hashed.map(digest.hash) ?? Data(count: digest.size))
        }
        for start in stride(from: 0, to: codeLimit, by: Self.pageSize) {
            directory.append(digest.hash(code.subdata(in: start ..< min(start + Self.pageSize, codeLimit))))
        }
        return directory
    }

    private static func wrapped(_ magic: UInt32, _ content: Data) -> Data {
        var blob = Data()
        blob.appendBigEndian(magic)
        blob.appendBigEndian(UInt32(8 + content.count))
        return blob + content
    }

    static func requirements(identifier: String, commonName: String) -> Data {
        func padded(_ bytes: some Sequence<UInt8>) -> Data {
            let data = Data(bytes)
            return data + Data(count: (4 - data.count % 4) % 4)
        }
        var expression = Data()
        expression.appendBigEndian(6 as UInt32)
        expression.appendBigEndian(2 as UInt32)
        expression.appendBigEndian(UInt32(identifier.utf8.count))
        expression.append(padded(identifier.utf8))
        expression.appendBigEndian(6 as UInt32)
        expression.appendBigEndian(15 as UInt32)
        expression.appendBigEndian(6 as UInt32)
        expression.appendBigEndian(11 as UInt32)
        expression.appendBigEndian(0 as UInt32)
        expression.appendBigEndian(10 as UInt32)
        expression.append(padded("subject.CN".utf8))
        expression.appendBigEndian(1 as UInt32)
        expression.appendBigEndian(UInt32(commonName.utf8.count))
        expression.append(padded(commonName.utf8))
        expression.appendBigEndian(14 as UInt32)
        expression.appendBigEndian(1 as UInt32)
        expression.appendBigEndian(10 as UInt32)
        expression.append(padded([0x2A, 0x86, 0x48, 0x86, 0xF7, 0x63, 0x64, 0x06, 0x02, 0x01]))
        expression.appendBigEndian(0 as UInt32)

        var requirements = Data()
        requirements.appendBigEndian(0xFADE_0C01 as UInt32)
        requirements.appendBigEndian(UInt32(20 + 12 + expression.count))
        requirements.appendBigEndian(1 as UInt32)
        requirements.appendBigEndian(3 as UInt32)
        requirements.appendBigEndian(20 as UInt32)
        requirements.appendBigEndian(0xFADE_0C00 as UInt32)
        requirements.appendBigEndian(UInt32(12 + expression.count))
        requirements.appendBigEndian(1 as UInt32)
        return requirements + expression
    }

    static var emptyRequirements: Data {
        var requirements = Data()
        requirements.appendBigEndian(0xFADE_0C01 as UInt32)
        requirements.appendBigEndian(12 as UInt32)
        requirements.appendBigEndian(0 as UInt32)
        return requirements
    }

    static func identifier(in blob: Data) throws -> String? {
        guard blob.count >= 12 else {
            throw VPhoneSignError.malformed("the embedded signature is shorter than its header")
        }
        let magic: UInt32 = blob.bigEndianValue(at: 0)
        guard magic == 0xFADE_0CC0 else {
            throw VPhoneSignError.malformed(
                "the embedded signature has magic 0x\(String(magic, radix: 16))",
            )
        }
        let length = Int(blob.bigEndianValue(at: 4) as UInt32)
        guard length >= 12, length <= blob.count else {
            throw VPhoneSignError.malformed("the embedded signature length \(length) is out of bounds")
        }
        let count = Int(blob.bigEndianValue(at: 8) as UInt32)
        guard count <= (length - 12) / 8 else {
            throw VPhoneSignError.malformed("the embedded signature index does not fit")
        }

        var primaryOffset: Int?
        for index in 0 ..< count {
            let entry = 12 + index * 8
            guard blob.bigEndianValue(at: entry) as UInt32 == 0 else { continue }
            guard primaryOffset == nil else {
                throw VPhoneSignError.malformed("the embedded signature has more than one primary CodeDirectory")
            }
            primaryOffset = Int(blob.bigEndianValue(at: entry + 4) as UInt32)
        }
        guard let primaryOffset else { return nil }
        guard primaryOffset >= 12 + count * 8, primaryOffset <= length - 8 else {
            throw VPhoneSignError.malformed("the primary CodeDirectory offset is out of bounds")
        }
        let directoryMagic: UInt32 = blob.bigEndianValue(at: primaryOffset)
        guard directoryMagic == 0xFADE_0C02 else {
            throw VPhoneSignError.malformed(
                "the primary CodeDirectory has magic 0x\(String(directoryMagic, radix: 16))",
            )
        }
        let directoryLength = Int(blob.bigEndianValue(at: primaryOffset + 4) as UInt32)
        guard directoryLength >= 24, directoryLength <= length - primaryOffset else {
            throw VPhoneSignError.malformed("the primary CodeDirectory length is out of bounds")
        }
        let identifierOffset = Int(blob.bigEndianValue(at: primaryOffset + 20) as UInt32)
        guard identifierOffset >= 24, identifierOffset < directoryLength else {
            throw VPhoneSignError.malformed("the primary CodeDirectory identifier offset is out of bounds")
        }
        let identifierStart = primaryOffset + identifierOffset
        let identifierLimit = primaryOffset + directoryLength
        guard let identifierEnd = blob[identifierStart ..< identifierLimit].firstIndex(of: 0) else {
            throw VPhoneSignError.malformed("the primary CodeDirectory identifier is not terminated")
        }
        let bytes = blob.subdata(in: identifierStart ..< identifierEnd)
        guard !bytes.isEmpty, let identifier = String(data: bytes, encoding: .utf8) else {
            throw VPhoneSignError.malformed("the primary CodeDirectory identifier is not valid UTF-8")
        }
        return identifier
    }

    static func entitlementsXML(in blob: Data) -> Data? {
        guard blob.count >= 12 else { return nil }
        let count = Int(blob.bigEndianValue(at: 8) as UInt32)
        guard blob.holds(12, count * 8) else { return nil }
        var found: Data?
        for index in 0 ..< count where blob.bigEndianValue(at: 12 + index * 8) as UInt32 == 5 {
            let offset = Int(blob.bigEndianValue(at: 16 + index * 8) as UInt32)
            guard blob.holds(offset, 8) else { return nil }
            let length = Int(blob.bigEndianValue(at: offset + 4) as UInt32)
            guard length >= 8, blob.holds(offset, length) else { return nil }
            found = blob.subdata(in: offset + 8 ..< offset + length)
        }
        return found
    }

    static func needsAdHocUpgrade(in blob: Data) -> Bool {
        guard blob.count >= 12 else { return true }
        let magic: UInt32 = blob.bigEndianValue(at: 0)
        guard magic == 0xFADE_0CC0 else { return true }
        let length = Int(blob.bigEndianValue(at: 4) as UInt32)
        let count = Int(blob.bigEndianValue(at: 8) as UInt32)
        guard length >= 12, length <= blob.count, count <= (length - 12) / 8 else { return true }

        let indexEnd = 12 + count * 8
        for index in 0 ..< count {
            let entry = 12 + index * 8
            guard blob.bigEndianValue(at: entry) as UInt32 == 0x10000 else { continue }
            let offset = Int(blob.bigEndianValue(at: entry + 4) as UInt32)
            guard offset >= indexEnd, offset <= length - 8 else { return true }
            let wrapperMagic: UInt32 = blob.bigEndianValue(at: offset)
            let wrapperLength = Int(blob.bigEndianValue(at: offset + 4) as UInt32)
            guard wrapperMagic == 0xFADE_0B01, wrapperLength >= 8, wrapperLength <= length - offset else {
                return true
            }
            if wrapperLength > 8 {
                return false
            }
        }

        var codeDirectories = 0
        for index in 0 ..< count {
            let entry = 12 + index * 8
            let slot: UInt32 = blob.bigEndianValue(at: entry)
            guard slot == 0 || (0x1000 ... 0x1004).contains(slot) else { continue }
            let offset = Int(blob.bigEndianValue(at: entry + 4) as UInt32)
            guard offset >= indexEnd, offset <= length - 44 else { return true }
            let directoryMagic: UInt32 = blob.bigEndianValue(at: offset)
            let directoryLength = Int(blob.bigEndianValue(at: offset + 4) as UInt32)
            guard directoryMagic == 0xFADE_0C02, directoryLength >= 44, directoryLength <= length - offset else {
                return true
            }
            let flags: UInt32 = blob.bigEndianValue(at: offset + 12)
            if flags & 0x2 == 0 {
                return true
            }
            codeDirectories += 1
        }
        return codeDirectories == 0
    }
}
