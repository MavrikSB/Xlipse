// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

struct VPhoneSignEntitlements: Equatable {
    enum Value: Equatable {
        case boolean(Bool)
        case integer(Integer)
        case string(String)
        case data(Data)
        case array([Value])
        case dictionary([Entry])
    }

    struct Integer: Equatable {
        var raw: UInt64
        var isUnsigned: Bool

        init(raw: UInt64, isUnsigned: Bool = false) {
            self.raw = raw
            self.isUnsigned = isUnsigned
        }

        var text: String {
            isUnsigned ? "\(raw)" : "\(Int64(bitPattern: raw))"
        }
    }

    struct Entry: Equatable {
        var key: String
        var value: Value
    }

    private(set) var entries: [Entry]

    init(xml: Data) throws {
        guard !xml.isEmpty else {
            entries = []
            return
        }
        var reader = Reader(xml)
        entries = try reader.read()
    }

    var isEmpty: Bool {
        entries.isEmpty
    }

    mutating func merge(_ other: VPhoneSignEntitlements) {
        for entry in other.entries {
            if let index = entries.firstIndex(where: { $0.key.utf8.elementsEqual(entry.key.utf8) }) {
                entries[index].value = entry.value
            } else {
                entries.append(entry)
            }
        }
    }

    func executableSegmentFlags(mainBinary: Bool) -> UInt64 {
        let flags: [(key: String, bit: UInt64)] = [
            ("get-task-allow", 0x10), ("run-unsigned-code", 0x10), ("com.apple.private.cs.debugger", 0x20),
            ("dynamic-codesigning", 0x40), ("com.apple.private.skip-library-validation", 0x80),
            ("com.apple.private.amfi.can-load-cdhash", 0x100), ("com.apple.private.amfi.can-execute-cdhash", 0x100),
        ]
        return flags.reduce(mainBinary ? 1 : 0) { result, flag in
            entries.first { $0.key.utf8.elementsEqual(flag.key.utf8) }?.value == .boolean(true)
                ? result | flag.bit
                : result
        }
    }

    func xml() throws -> Data {
        let foundation = try? PropertyListSerialization.data(
            fromPropertyList: Self.foundation(.dictionary(entries)),
            format: .xml,
            options: 0,
        )
        guard Self.document(.dictionary(entries), sorted: true) == foundation else {
            throw VPhoneSignError.unsupportedEntitlements("Foundation and libplist would write this list differently")
        }
        return Self.document(.dictionary(entries), sorted: false)
    }

    var der: Data {
        Data(Self.der(.dictionary(entries)))
    }

    private static func document(_ value: Value, sorted: Bool) -> Data {
        var out = Array("""
        <?xml version="1.0" encoding="UTF-8"?>
        <!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
        <plist version="1.0">

        """.utf8)
        write(value, depth: 0, sorted: sorted, into: &out)
        out += "</plist>\n".utf8
        return Data(out)
    }

    private static func foundation(_ value: Value) -> Any {
        switch value {
        case let .boolean(value): NSNumber(value: value)
        case let .integer(value):
            value.isUnsigned ? NSNumber(value: value.raw) : NSNumber(value: Int64(bitPattern: value.raw))
        case let .string(value): NSString(string: value)
        case let .data(value): NSData(data: value)
        case let .array(values): NSArray(array: values.map(foundation))
        case let .dictionary(entries):
            NSDictionary(
                objects: entries.map { foundation($0.value) },
                forKeys: entries.map { NSString(string: $0.key) },
            )
        }
    }

    private static func write(_ value: Value, depth: Int, sorted: Bool, into out: inout [UInt8]) {
        let indent = [UInt8](repeating: 0x09, count: depth)
        out += indent
        func text(_ tag: String, _ content: String) {
            out += "<\(tag)>".utf8
            for byte in content.utf8 {
                switch byte {
                case UInt8(ascii: "<"): out += "&lt;".utf8
                case UInt8(ascii: ">"): out += "&gt;".utf8
                case UInt8(ascii: "&"): out += "&amp;".utf8
                default: out.append(byte)
                }
            }
            out += "</\(tag)>\n".utf8
        }
        switch value {
        case let .boolean(value):
            out += (value ? "<true/>\n" : "<false/>\n").utf8
        case let .integer(value):
            out += "<integer>\(value.text)</integer>\n".utf8
        case let .string(value):
            text("string", value)
        case let .data(value):
            out += "<data>\n".utf8
            let lineIndent = [UInt8](repeating: 0x09, count: min(depth, 8))
            let perLine = (76 - lineIndent.count * 8) / 4 * 3
            for start in stride(from: 0, to: value.count, by: perLine) {
                let line = value.dropFirst(start).prefix(perLine)
                out += lineIndent + Data(line).base64EncodedString().utf8 + [0x0A]
            }
            out += indent + "</data>\n".utf8
        case let .array(values):
            guard !values.isEmpty else {
                out += "<array/>\n".utf8
                return
            }
            out += "<array>\n".utf8
            for value in values {
                write(value, depth: depth + 1, sorted: sorted, into: &out)
            }
            out += indent + "</array>\n".utf8
        case let .dictionary(entries):
            guard !entries.isEmpty else {
                out += "<dict/>\n".utf8
                return
            }
            out += "<dict>\n".utf8
            for entry in sorted
                ? entries.sorted(by: { $0.key.utf16.lexicographicallyPrecedes($1.key.utf16) })
                : entries
            {
                out += indent + [0x09]
                text("key", entry.key)
                write(entry.value, depth: depth + 1, sorted: sorted, into: &out)
            }
            out += indent + "</dict>\n".utf8
        }
    }

    private static func der(_ value: Value) -> [UInt8] {
        switch value {
        case let .boolean(value):
            [0x01, 0x01, value ? 1 : 0]
        case let .integer(value):
            tagged(0x02, bigEndian(value.raw))
        case let .string(value):
            tagged(0x0C, Array(value.utf8))
        case let .data(value):
            tagged(0x04, Array(value))
        case let .array(values):
            tagged(0x30, values.flatMap(der))
        case let .dictionary(entries):
            tagged(
                0x31,
                entries.map { tagged(0x30, tagged(0x0C, Array($0.key.utf8)) + der($0.value)) }
                    .sorted { $0.lexicographicallyPrecedes($1) }
                    .flatMap(\.self),
            )
        }
    }

    private static func tagged(_ tag: UInt8, _ content: [UInt8]) -> [UInt8] {
        guard content.count >= 0x80 else { return [tag, UInt8(content.count)] + content }
        let length = bigEndian(UInt64(content.count))
        return [tag, 0x80 | UInt8(length.count)] + length + content
    }

    private static func bigEndian(_ value: UInt64) -> [UInt8] {
        let bytes = Array(withUnsafeBytes(of: value.bigEndian, Array.init).drop { $0 == 0 })
        return bytes.isEmpty ? [0] : bytes
    }
}
