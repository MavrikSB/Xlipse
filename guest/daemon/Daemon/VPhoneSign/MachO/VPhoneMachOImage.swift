// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import MachO

struct VPhoneMachOImage {
    struct Segment {
        let commandOffset: Int
        let name: String
        let fileOffset: UInt64
        let fileSize: UInt64
        let initialProtection: Int32
        let sections: [(name: String, offset: UInt32, size: UInt64)]
    }

    let range: Range<Int>
    let image: Data
    let cpuType: cpu_type_t
    let fileType: UInt32
    let commandCount: UInt32
    let commandsSize: Int
    let segments: [Segment]
    let commands: [(command: UInt32, offset: Int, size: Int)]
    let signature: (commandOffset: Int, dataOffset: Int, dataSize: Int)?
    let stringTableEnd: UInt64?
    let digests: [VPhoneCodeSignature.Digest]

    private static let headerSize = MemoryLayout<mach_header_64>.size
    private static let linkedit = "__LINKEDIT"

    static let armCPUTypes: Set<cpu_type_t> = [CPU_TYPE_ARM64]
    static let preservedCPUTypes: Set<cpu_type_t> = [CPU_TYPE_ARM, CPU_TYPE_ARM64_32]

    init(file: Data, range: Range<Int>) throws {
        guard file.holds(range.lowerBound, range.count), range.count >= Self.headerSize else {
            throw VPhoneSignError.malformed("slice at \(range.lowerBound) runs past the end of the file")
        }
        let image = file.subdata(in: range)
        let magic: UInt32 = image.littleEndianValue(at: 0)
        guard magic == MH_MAGIC_64 else {
            guard magic == MH_MAGIC || magic == MH_CIGAM || magic == MH_CIGAM_64 else {
                throw VPhoneSignError.notMachO("slice at \(range.lowerBound) has magic 0x\(String(magic, radix: 16))")
            }
            throw VPhoneSignError.unsupportedSlice("slice at \(range.lowerBound) is not 64-bit little-endian")
        }

        self.range = range
        self.image = image
        cpuType = cpu_type_t(bitPattern: image.littleEndianValue(at: 4) as UInt32)
        guard Self.armCPUTypes.contains(cpuType) else {
            throw VPhoneSignError.unsupportedSlice(
                "slice at \(range.lowerBound) is cputype \(cpuType); this signer is ARM only",
            )
        }
        fileType = image.littleEndianValue(at: 12)
        commandCount = image.littleEndianValue(at: 16)
        commandsSize = Int(image.littleEndianValue(at: 20) as UInt32)
        guard Self.headerSize + commandsSize <= image.count else {
            throw VPhoneSignError.malformed("load commands run past the end of the slice")
        }

        var segments: [Segment] = []
        var commands: [(command: UInt32, offset: Int, size: Int)] = []
        var signature: (Int, Int, Int)?
        var stringTableEnd: UInt64?
        var digests: [VPhoneCodeSignature.Digest]?
        var cursor = 0
        for _ in 0 ..< commandCount {
            guard cursor + 8 <= commandsSize else {
                throw VPhoneSignError.malformed("a load command starts past the end of the command area")
            }
            let start = Self.headerSize + cursor
            let command: UInt32 = image.littleEndianValue(at: start)
            let size = Int(image.littleEndianValue(at: start + 4) as UInt32)
            guard size >= 8, size % 8 == 0, cursor + size <= commandsSize else {
                throw VPhoneSignError.malformed("load command 0x\(String(command, radix: 16)) has size \(size)")
            }
            commands.append((command, cursor, size))
            if let choice = try Self.digests(in: image, command: command, at: start, size: size) {
                digests = choice
            }
            switch command {
            case UInt32(LC_CODE_SIGNATURE):
                guard size >= MemoryLayout<linkedit_data_command>.size else {
                    throw VPhoneSignError.malformed("LC_CODE_SIGNATURE is \(size) bytes")
                }
                signature = (
                    cursor,
                    Int(image.littleEndianValue(at: start + 8) as UInt32),
                    Int(image.littleEndianValue(at: start + 12) as UInt32),
                )
            case UInt32(LC_SYMTAB):
                guard size >= MemoryLayout<symtab_command>.size else {
                    throw VPhoneSignError.malformed("LC_SYMTAB is \(size) bytes")
                }
                let offset: UInt32 = image.littleEndianValue(at: start + 16)
                let length: UInt32 = image.littleEndianValue(at: start + 20)
                stringTableEnd = offset == 0 && length == 0 ? nil : UInt64(offset) + UInt64(length)
            case UInt32(LC_SEGMENT_64):
                try segments.append(Self.segment(in: image, at: start, commandOffset: cursor, size: size))
            default:
                break
            }
            cursor += size
        }
        self.segments = segments
        self.commands = commands
        self.signature = signature
        self.stringTableEnd = stringTableEnd
        self.digests = digests ?? [.sha1, .sha256]

        if let signature {
            guard image.holds(signature.1, signature.2) else {
                throw VPhoneSignError.malformed("the existing signature runs past the end of the slice")
            }
            guard signature.1 + signature.2 == image.count else {
                throw VPhoneSignError.malformed("the existing signature does not end the slice")
            }
        }
        guard segments.contains(where: { $0.name == Self.linkedit }) else {
            throw VPhoneSignError.malformed("no __LINKEDIT segment")
        }
    }

    private static func segment(in image: Data, at start: Int, commandOffset: Int, size: Int) throws -> Segment {
        guard size >= MemoryLayout<segment_command_64>.size else {
            throw VPhoneSignError.malformed("LC_SEGMENT_64 is \(size) bytes")
        }
        let fileOffset: UInt64 = image.littleEndianValue(at: start + 40)
        let fileSize: UInt64 = image.littleEndianValue(at: start + 48)
        guard fileOffset <= UInt64(image.count), fileSize <= UInt64(image.count) - fileOffset else {
            throw VPhoneSignError.malformed("a segment runs past the end of the slice")
        }
        let count = Int(image.littleEndianValue(at: start + 64) as UInt32)
        let sectionSize = MemoryLayout<section_64>.size
        guard MemoryLayout<segment_command_64>.size + count * sectionSize <= size else {
            throw VPhoneSignError.malformed("a segment claims \(count) sections it has no room for")
        }
        var sections: [(String, UInt32, UInt64)] = []
        for index in 0 ..< count {
            let section = start + MemoryLayout<segment_command_64>.size + index * sectionSize
            sections.append((
                Self.name(in: image, at: section),
                image.littleEndianValue(at: section + 48),
                image.littleEndianValue(at: section + 40),
            ))
        }
        return Segment(
            commandOffset: commandOffset,
            name: Self.name(in: image, at: start + 8),
            fileOffset: fileOffset,
            fileSize: fileSize,
            initialProtection: Int32(bitPattern: image.littleEndianValue(at: start + 60) as UInt32),
            sections: sections,
        )
    }

    private static func digests(
        in image: Data,
        command: UInt32,
        at start: Int,
        size: Int,
    ) throws -> [VPhoneCodeSignature.Digest]? {
        func version(_ value: UInt32) -> (major: UInt32, minor: UInt32) {
            (value >> 16, (value >> 8) & 0xFF)
        }
        switch command {
        case UInt32(LC_BUILD_VERSION):
            guard size >= MemoryLayout<build_version_command>.size else {
                throw VPhoneSignError.malformed("LC_BUILD_VERSION is \(size) bytes")
            }
            let platform: UInt32 = image.littleEndianValue(at: start + 8)
            let (major, minor) = version(image.littleEndianValue(at: start + 12))
            switch platform {
            case UInt32(PLATFORM_MACOS) where major >= 10 && minor >= 12,
                 UInt32(PLATFORM_IOS) where major >= 11,
                 UInt32(PLATFORM_TVOS) where major >= 11:
                return [.sha256]
            default:
                return [.sha1, .sha256]
            }
        case UInt32(LC_VERSION_MIN_IPHONEOS), UInt32(LC_VERSION_MIN_TVOS):
            guard size >= MemoryLayout<version_min_command>.size else {
                throw VPhoneSignError.malformed("a version command is \(size) bytes")
            }
            return version(image.littleEndianValue(at: start + 8)).major >= 11 ? [.sha256] : [.sha1, .sha256]
        default:
            return nil
        }
    }

    private static func name(in image: Data, at offset: Int) -> String {
        String(decoding: image[offset ..< offset + 16].prefix { $0 != 0 }, as: UTF8.self)
    }

    var executableSegment: (base: UInt64, limit: UInt64) {
        var base = UInt64.max
        var end: UInt64 = 0
        for segment in segments where segment.initialProtection & VM_PROT_EXECUTE != 0 {
            base = min(base, segment.fileOffset)
            end = max(end, segment.fileOffset &+ segment.fileSize)
        }
        return (base, end &- base)
    }

    var infoPlist: Data? {
        var found: (UInt64, UInt64)?
        for segment in segments where segment.name == "__TEXT" {
            for section in segment.sections where section.name == "__info_plist" {
                found = (segment.fileOffset &+ UInt64(section.offset), section.size)
            }
        }
        guard let found else { return nil }
        let start = Int(UInt32(truncatingIfNeeded: found.0))
        guard image.holds(start, Int(found.1)) else { return nil }
        return image.subdata(in: start ..< start + Int(found.1))
    }

    var embeddedEntitlements: Data? {
        guard let signature, signature.dataSize >= 12 else { return nil }
        let blob = image.subdata(in: signature.dataOffset ..< signature.dataOffset + signature.dataSize)
        return VPhoneCodeSignature.entitlementsXML(in: blob)
    }

    func embeddedIdentifier() throws -> String? {
        guard let signature else { return nil }
        let blob = image.subdata(in: signature.dataOffset ..< signature.dataOffset + signature.dataSize)
        guard let identifier = try VPhoneCodeSignature.identifier(in: blob) else {
            throw VPhoneSignError.malformed("the embedded signature has no primary CodeDirectory")
        }
        return identifier
    }

    var needsAdHocLibraryUpgrade: Bool {
        guard fileType == UInt32(MH_DYLIB) || fileType == UInt32(MH_BUNDLE) else { return false }
        guard let signature else { return true }
        let blob = image[signature.dataOffset ..< signature.dataOffset + signature.dataSize]
        return VPhoneCodeSignature.needsAdHocUpgrade(in: blob)
    }

    func codeEnd() throws -> Int {
        let signatureStart = signature.map(\.dataOffset) ?? image.count
        guard let stringTableEnd else { return signatureStart }
        guard stringTableEnd <= UInt64(UInt32.max), stringTableEnd <= UInt64(signatureStart) else {
            throw VPhoneSignError.malformed("the string table ends past the signature")
        }
        return Int(stringTableEnd)
    }

    var linkeditAlignment: Int {
        14
    }

    func signed(
        alignment: Int,
        signatureSize: (_ codeLimit: Int) -> Int,
        makeSignature: (_ code: Data, _ codeLimit: Int) throws -> Data,
    ) throws -> Data {
        let codeEnd = try codeEnd()
        let codeLimit = codeEnd.aligned(to: 16)
        let size = signatureSize(codeLimit).aligned(to: 16)

        var carried = commands.filter { $0.command != UInt32(LC_CODE_SIGNATURE) }
        let commandSize = MemoryLayout<linkedit_data_command>.size
        var rebuilt = carried.reduce(0) { $0 + $1.size } + commandSize

        let content = segments.flatMap { segment in
            segment.sections.map { UInt64($0.offset) }
                + (segment.sections.isEmpty && segment.fileSize > 0 ? [segment.fileOffset] : [])
        }
        let firstContent = content.filter { $0 > 0 }.min() ?? 0
        if UInt64(Self.headerSize + max(rebuilt, commandsSize)) > firstContent,
           carried.contains(where: { $0.command == UInt32(LC_SOURCE_VERSION) })
        {
            carried.removeAll { $0.command == UInt32(LC_SOURCE_VERSION) }
            rebuilt = carried.reduce(0) { $0 + $1.size } + commandSize
        }
        if UInt64(Self.headerSize + max(rebuilt, commandsSize)) > firstContent,
           carried.contains(where: { $0.command == UInt32(LC_UUID) })
        {
            carried.removeAll { $0.command == UInt32(LC_UUID) }
            rebuilt = carried.reduce(0) { $0 + $1.size } + commandSize
        }

        guard UInt64(Self.headerSize + max(rebuilt, commandsSize)) <= firstContent,
              firstContent <= UInt64(codeEnd)
        else {
            throw VPhoneSignError.noRoom(
                "content starts at \(firstContent), \(Self.headerSize + rebuilt) bytes of commands",
            )
        }

        var area = Data()
        for command in carried {
            var bytes = image.subdata(
                in: Self.headerSize + command.offset ..< Self.headerSize + command.offset + command.size,
            )
            if command.command == UInt32(LC_SEGMENT_64), Self.name(in: bytes, at: 8) == Self.linkedit {
                let start: UInt64 = bytes.littleEndianValue(at: 40)
                let end = UInt64(codeLimit + size)
                guard start < end else {
                    throw VPhoneSignError.malformed("__LINKEDIT starts past the end of the signature")
                }
                let grown = Int(end - start)
                bytes.storeLittleEndian(UInt64(grown.aligned(to: 1 << alignment)), at: 32)
                bytes.storeLittleEndian(UInt64(grown), at: 48)
            }
            area.append(bytes)
        }
        var signatureCommand = Data(count: commandSize)
        signatureCommand.storeLittleEndian(UInt32(LC_CODE_SIGNATURE), at: 0)
        signatureCommand.storeLittleEndian(UInt32(commandSize), at: 4)
        signatureCommand.storeLittleEndian(UInt32(codeLimit), at: 8)
        signatureCommand.storeLittleEndian(UInt32(size), at: 12)
        area.append(signatureCommand)
        area.append(Data(count: max(0, commandsSize - rebuilt)))

        var code = image.prefix(codeEnd) + Data(count: codeLimit - codeEnd)
        guard code.holds(Self.headerSize, area.count) else {
            throw VPhoneSignError.noRoom("the slice ends inside the command area")
        }
        code.replaceSubrange(Self.headerSize ..< Self.headerSize + area.count, with: area)
        code.storeLittleEndian(UInt32(carried.count + 1), at: 16)
        code.storeLittleEndian(UInt32(rebuilt), at: 20)

        let blob = try makeSignature(code, codeLimit)
        guard blob.count <= size else {
            throw VPhoneSignError.malformed("the signature grew between being measured and being written")
        }
        return code + blob + Data(count: size - blob.count)
    }
}

struct VPhoneMachOFile {
    struct Architecture {
        let cpuType: UInt32
        let cpuSubtype: UInt32
        let alignment: UInt32
        let preservedImage: Data?
    }

    let slices: [VPhoneMachOImage]
    let architectures: [Architecture]?

    init(data: Data) throws {
        let data = data.startIndex == 0 ? data : Data(data)
        guard data.count >= 8 else {
            throw VPhoneSignError.notMachO("the file is \(data.count) bytes")
        }
        let magic: UInt32 = data.littleEndianValue(at: 0)
        switch magic {
        case FAT_CIGAM:
            let count = Int(data.bigEndianValue(at: 4) as UInt32)
            let size = MemoryLayout<fat_arch>.size
            guard (1 ..< 20).contains(count) else {
                throw VPhoneSignError.notMachO("a fat header claiming \(count) architectures")
            }
            guard data.holds(8, count * size) else {
                throw VPhoneSignError.malformed("a fat header of \(count) architectures does not fit")
            }
            var architectures: [Architecture] = []
            var slices: [VPhoneMachOImage] = []
            for index in 0 ..< count {
                let entry = 8 + index * size
                let offset = Int(data.bigEndianValue(at: entry + 8) as UInt32)
                let length = Int(data.bigEndianValue(at: entry + 12) as UInt32)
                let alignment: UInt32 = data.bigEndianValue(at: entry + 16)
                guard data.holds(offset, length) else {
                    throw VPhoneSignError.malformed("architecture \(index) runs past the end of the file")
                }
                guard alignment <= 30 else {
                    throw VPhoneSignError.malformed("architecture \(index) is aligned to 2^\(alignment)")
                }
                let cpuType: UInt32 = data.bigEndianValue(at: entry)
                let cpuSubtype: UInt32 = data.bigEndianValue(at: entry + 4)
                var preservedImage: Data?
                if VPhoneMachOImage.preservedCPUTypes.contains(cpu_type_t(bitPattern: cpuType)) {
                    let headerSize = MemoryLayout<mach_header>.size
                    guard length >= headerSize,
                          data.littleEndianValue(at: offset) as UInt32 == MH_MAGIC,
                          data.littleEndianValue(at: offset + 4) as UInt32 == cpuType,
                          data.littleEndianValue(at: offset + 8) as UInt32 == cpuSubtype
                    else {
                        throw VPhoneSignError.malformed("architecture \(index) has an inconsistent ARM header")
                    }
                    let commandsSize = Int(data.littleEndianValue(at: offset + 20) as UInt32)
                    let commandCount = Int(data.littleEndianValue(at: offset + 16) as UInt32)
                    guard commandsSize <= length - headerSize, commandCount <= commandsSize / 8 else {
                        throw VPhoneSignError.malformed("architecture \(index) has an invalid load command area")
                    }
                    preservedImage = data.subdata(in: offset ..< offset + length)
                } else {
                    try slices.append(VPhoneMachOImage(file: data, range: offset ..< offset + length))
                }
                architectures.append(Architecture(
                    cpuType: cpuType,
                    cpuSubtype: cpuSubtype,
                    alignment: alignment,
                    preservedImage: preservedImage,
                ))
            }
            guard !slices.isEmpty else {
                throw VPhoneSignError.unsupportedSlice("a fat file with only 32-bit ARM slices")
            }
            self.architectures = architectures
            self.slices = slices
        case FAT_MAGIC, FAT_CIGAM_64, FAT_MAGIC_64:
            throw VPhoneSignError.unsupportedSlice("a fat file this signer does not read")
        default:
            architectures = nil
            slices = try [VPhoneMachOImage(file: data, range: 0 ..< data.count)]
        }
    }

    func assembled(_ images: [Data]) throws -> Data {
        guard let architectures else { return images[0] }
        var header = Data()
        header.appendBigEndian(FAT_MAGIC)
        header.appendBigEndian(UInt32(architectures.count))
        var body = Data()
        let bodyStart = 8 + architectures.count * MemoryLayout<fat_arch>.size
        var signedIndex = 0
        for architecture in architectures {
            let image: Data
            if let preservedImage = architecture.preservedImage {
                image = preservedImage
            } else {
                image = images[signedIndex]
                signedIndex += 1
            }
            let offset = (bodyStart + body.count).aligned(to: 1 << Int(architecture.alignment))
            body.append(Data(count: offset - bodyStart - body.count))
            body.append(image)
            guard let start = UInt32(exactly: offset), let size = UInt32(exactly: image.count) else {
                throw VPhoneSignError.malformed("a slice does not fit a 32-bit fat header")
            }
            for field in [architecture.cpuType, architecture.cpuSubtype, start, size, architecture.alignment] {
                header.appendBigEndian(field)
            }
        }
        return header + body
    }
}
