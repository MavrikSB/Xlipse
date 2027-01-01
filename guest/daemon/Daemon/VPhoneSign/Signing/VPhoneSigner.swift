// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import MachO

public protocol VPhoneSigningIdentity: Sendable {
    var commonName: String { get }
    var teamIdentifier: String { get }
    func cms(codeDirectory: Data, cdHashes: [Data]) throws -> Data
}

public struct VPhoneSignOptions {
    public enum Style: Sendable {
        case ldid
        case appleAdHoc
    }

    public var identifier: String?
    public var entitlements: Data?
    public var mergesExisting = false
    public var style = Style.ldid
    public var identity: (any VPhoneSigningIdentity)?

    public init(
        identifier: String? = nil,
        entitlements: Data? = nil,
        mergesExisting: Bool = false,
        style: Style = .ldid,
        identity: (any VPhoneSigningIdentity)? = nil,
    ) {
        self.identifier = identifier
        self.entitlements = entitlements
        self.mergesExisting = mergesExisting
        self.style = style
        self.identity = identity
    }
}

public enum VPhoneSigner {
    static let cmsReservation = 0x3000

    @discardableResult
    public static func sign(fileAt url: URL, options: VPhoneSignOptions = .init()) throws -> Data {
        var options = options
        options.identifier = options.identifier ?? url.lastPathComponent
        let (data, original) = try readSource(url)
        let signed = try sign(data, options: options)
        try replace(url, with: signed, preserving: original)
        return signed
    }

    @discardableResult
    public static func upgradeAdHocLibrary(fileAt url: URL) throws -> Bool {
        let (data, original) = try readSource(url)
        let file = try VPhoneMachOFile(data: data)
        let upgraded = try signSlices(in: file, digests: [.sha256]) { slice in
            guard slice.needsAdHocLibraryUpgrade else { return nil }
            let identifier = (try? slice.embeddedIdentifier()) ?? url.lastPathComponent
            return (identifier, VPhoneSignOptions(mergesExisting: true, style: .appleAdHoc))
        }
        guard let upgraded else { return false }
        try replace(url, with: upgraded, preserving: original)
        return true
    }

    private static func readSource(_ url: URL) throws -> (Data, stat) {
        let input = open(url.path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW)
        guard input >= 0 else { throw POSIXError(.init(rawValue: errno) ?? .EIO) }
        let source = FileHandle(fileDescriptor: input, closeOnDealloc: true)
        var original = stat()
        guard fstat(source.fileDescriptor, &original) == 0 else { throw POSIXError(.init(rawValue: errno) ?? .EIO) }
        guard (original.st_mode & S_IFMT) == S_IFREG else { throw POSIXError(.EINVAL) }
        let data: Data
        let size = Int(original.st_size)
        if size > 0,
           let bytes = mmap(nil, size, PROT_READ, MAP_PRIVATE, source.fileDescriptor, 0), bytes != MAP_FAILED {
            data = Data(bytesNoCopy: bytes, count: size, deallocator: .unmap)
        } else {
            data = try source.readToEnd() ?? Data()
        }
        try source.close()
        return (data, original)
    }

    private static func replace(_ url: URL, with rewritten: Data, preserving original: stat) throws {
        let temporary = url.deletingLastPathComponent().appendingPathComponent(".vphonesign.\(UUID().uuidString)")
        let fd = open(temporary.path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0o600)
        guard fd >= 0 else { throw POSIXError(.init(rawValue: errno) ?? .EIO) }
        let handle = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        do {
            try handle.write(contentsOf: rewritten)
            var mode = original.st_mode & 0o7777
            if fchown(fd, original.st_uid, original.st_gid) != 0 {
                let code = errno
                guard code == EPERM, geteuid() != 0 else { throw POSIXError(.init(rawValue: code) ?? .EIO) }
                mode &= ~mode_t(S_ISUID | S_ISGID)
            }
            guard fchmod(fd, mode) == 0 else { throw POSIXError(.init(rawValue: errno) ?? .EIO) }
            try handle.close()
            guard rename(temporary.path, url.path) == 0 else {
                throw VPhoneSignError.signingFailed("cannot replace \(url.path): \(String(cString: strerror(errno)))")
            }
        } catch {
            unlink(temporary.path)
            throw error
        }
    }

    public static func sign(_ data: Data, options: VPhoneSignOptions) throws -> Data {
        guard let identifier = options.identifier else {
            throw VPhoneSignError.signingFailed("no identifier, and no file name to take one from")
        }
        let file = try VPhoneMachOFile(data: data)

        let digests = options.style == .appleAdHoc ? [.sha256] : file.slices[0].digests
        return try signSlices(in: file, digests: digests) { _ in (identifier, options) } ?? data
    }

    private static func signSlices(
        in file: VPhoneMachOFile,
        digests: [VPhoneCodeSignature.Digest],
        select: (VPhoneMachOImage) -> (String, VPhoneSignOptions)?,
    ) throws -> Data? {
        var changed = false
        let architectures = file.architectures?.filter { $0.preservedImage == nil }

        var images: [Data] = []
        for (index, slice) in file.slices.enumerated() {
            guard let (identifier, options) = select(slice) else {
                images.append(slice.image)
                continue
            }
            changed = true
            let alignment = architectures.map { Int($0[index].alignment) } ?? slice.linkeditAlignment
            let signature = try signature(
                for: slice,
                identifier: identifier,
                digests: digests,
                options: options,
            )
            let executable = slice.executableSegment
            try images.append(slice.signed(
                alignment: alignment,
                signatureSize: { signature.allocation(codeLimit: $0) },
                makeSignature: { code, codeLimit in
                    try signature.blob(
                        code: code,
                        codeLimit: codeLimit,
                        executable: executable,
                        cms: cmsBuilder(options: options),
                    )
                },
            ))
        }
        return changed ? try file.assembled(images) : nil
    }

    private static func cmsBuilder(
        options: VPhoneSignOptions,
    ) -> ((Data, [Data]) throws -> Data)? {
        if let identity = options.identity {
            return { try identity.cms(codeDirectory: $0, cdHashes: $1) }
        }
        return options.style == .appleAdHoc ? { _, _ in Data() } : nil
    }

    private static func signature(
        for slice: VPhoneMachOImage,
        identifier: String,
        digests: [VPhoneCodeSignature.Digest],
        options: VPhoneSignOptions,
    ) throws -> VPhoneCodeSignature {
        var signature = VPhoneCodeSignature(identifier: identifier)
        signature.digests = digests
        signature.infoPlist = slice.infoPlist

        let mainBinary = slice.fileType == UInt32(MH_EXECUTE)
        switch options.style {
        case .ldid:
            signature.teamIdentifier = options.identity?.teamIdentifier ?? ""
            signature.requirementsBlob = VPhoneCodeSignature.requirements(
                identifier: identifier,
                commonName: options.identity?.commonName ?? "",
            )
            signature.cmsReservation = options.identity == nil ? nil : cmsReservation
        case .appleAdHoc:
            signature.requirementsBlob = VPhoneCodeSignature.emptyRequirements
            signature.flags = 0x2
            signature.cmsReservation = 0
        }

        let existing = options.mergesExisting ? slice.embeddedEntitlements : nil
        if existing?.isEmpty == false || options.entitlements?.isEmpty == false {
            var combined = try VPhoneSignEntitlements(xml: existing ?? Data())
            try combined.merge(VPhoneSignEntitlements(xml: options.entitlements ?? Data()))
            signature.entitlements = try (combined.xml(), combined.der)
            signature.executableSegmentFlags = combined.executableSegmentFlags(mainBinary: mainBinary)
        } else {
            signature.executableSegmentFlags = mainBinary ? 1 : 0
        }
        return signature
    }

    public static func identifier(ofFileAt url: URL) throws -> String? {
        try identifier(in: Data(contentsOf: url, options: .mappedIfSafe))
    }

    public static func identifier(in data: Data) throws -> String? {
        let identifiers = try VPhoneMachOFile(data: data).slices.compactMap { try $0.embeddedIdentifier() }
        guard let identifier = identifiers.first else { return nil }
        guard identifiers.allSatisfy({ $0 == identifier }) else {
            throw VPhoneSignError.malformed("the slices have different CodeDirectory identifiers")
        }
        return identifier
    }

    public static func entitlements(ofFileAt url: URL) throws -> [Data] {
        try entitlements(in: Data(contentsOf: url, options: .mappedIfSafe))
    }

    public static func entitlements(in data: Data) throws -> [Data] {
        try VPhoneMachOFile(data: data).slices.compactMap(\.embeddedEntitlements)
    }

    public static func needsAdHocLibraryResign(fileAt url: URL) -> Bool {
        guard let data = try? Data(contentsOf: url, options: .mappedIfSafe) else { return false }
        return needsAdHocLibraryResign(in: data)
    }

    public static func needsAdHocLibraryResign(in data: Data) -> Bool {
        guard data.count >= 8 else { return false }
        let magic: UInt32 = data.littleEndianValue(at: 0)
        var sliceRanges: [Range<Int>] = []
        switch magic {
        case FAT_CIGAM:
            let count = Int(data.bigEndianValue(at: 4) as UInt32)
            let entrySize = MemoryLayout<fat_arch>.size
            guard (1 ..< 20).contains(count), data.holds(8, count * entrySize) else { return false }
            for index in 0 ..< count {
                let entry = 8 + index * entrySize
                let cpuType = cpu_type_t(bitPattern: data.bigEndianValue(at: entry) as UInt32)
                if VPhoneMachOImage.preservedCPUTypes.contains(cpuType) { continue }
                guard VPhoneMachOImage.armCPUTypes.contains(cpuType) else { return false }
                let offset = Int(data.bigEndianValue(at: entry + 8) as UInt32)
                let length = Int(data.bigEndianValue(at: entry + 12) as UInt32)
                guard data.holds(offset, length) else { return false }
                sliceRanges.append(offset ..< offset + length)
            }
            guard !sliceRanges.isEmpty else { return false }
        case MH_MAGIC_64:
            sliceRanges.append(0 ..< data.count)
        default:
            return false
        }

        let headerSize = MemoryLayout<mach_header_64>.size
        let libraryTypes: Set<UInt32> = [UInt32(MH_DYLIB), UInt32(MH_BUNDLE)]
        for range in sliceRanges {
            guard range.count >= headerSize else { return false }
            let base = range.lowerBound
            guard data.littleEndianValue(at: base) as UInt32 == MH_MAGIC_64 else { return false }
            let cpuType = cpu_type_t(bitPattern: data.littleEndianValue(at: base + 4) as UInt32)
            guard VPhoneMachOImage.armCPUTypes.contains(cpuType) else { return false }
            let fileType: UInt32 = data.littleEndianValue(at: base + 12)
            guard libraryTypes.contains(fileType) else { continue }

            let commandCount: UInt32 = data.littleEndianValue(at: base + 16)
            let commandsSize = Int(data.littleEndianValue(at: base + 20) as UInt32)
            guard headerSize + commandsSize <= range.count else { return false }

            var signature: (offset: Int, size: Int)?
            var hasLinkedit = false
            var cursor = 0
            for _ in 0 ..< commandCount {
                guard cursor + 8 <= commandsSize else { return false }
                let start = base + headerSize + cursor
                let command: UInt32 = data.littleEndianValue(at: start)
                let size = Int(data.littleEndianValue(at: start + 4) as UInt32)
                guard size >= 8, size % 8 == 0, cursor + size <= commandsSize else { return false }
                if command == UInt32(LC_CODE_SIGNATURE), size >= MemoryLayout<linkedit_data_command>.size {
                    signature = (
                        Int(data.littleEndianValue(at: start + 8) as UInt32),
                        Int(data.littleEndianValue(at: start + 12) as UInt32),
                    )
                } else if command == UInt32(LC_SEGMENT_64), size >= MemoryLayout<segment_command_64>.size {
                    let segName = data[data.startIndex + start + 8 ..< data.startIndex + start + 24]
                        .prefix { $0 != 0 }
                    if segName.elementsEqual("__LINKEDIT".utf8) {
                        hasLinkedit = true
                    }
                }
                cursor += size
            }
            guard hasLinkedit else { return false }
            guard let signature else { return true }
            guard signature.offset >= 0, signature.size >= 0,
                  signature.offset <= range.count, signature.size <= range.count - signature.offset,
                  signature.offset + signature.size == range.count
            else { return false }
            let blobStart = data.startIndex + base + signature.offset
            let blob = data[blobStart ..< blobStart + signature.size]
            if VPhoneCodeSignature.needsAdHocUpgrade(in: blob) {
                return true
            }
        }
        return false
    }
}
