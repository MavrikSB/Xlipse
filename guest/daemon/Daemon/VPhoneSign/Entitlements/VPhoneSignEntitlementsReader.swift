// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

extension VPhoneSignEntitlements {
    struct Reader {
        private struct Frame {
            let isDictionary: Bool
            var key: String?
            var entries: [VPhoneSignEntitlements.Entry] = []
            var index: [[UInt8]: Int] = [:]
            var values: [VPhoneSignEntitlements.Value] = []

            mutating func set(_ key: String, _ value: VPhoneSignEntitlements.Value) {
                if let at = index[Array(key.utf8)] {
                    entries[at].value = value
                } else {
                    index[Array(key.utf8)] = entries.count
                    entries.append(VPhoneSignEntitlements.Entry(key: key, value: value))
                }
            }
        }

        private static let depth = 64

        private let bytes: [UInt8]
        private var at = 0
        private var stack: [Frame] = []
        private var root: [VPhoneSignEntitlements.Entry]?

        init(_ data: Data) {
            bytes = Array(data)
        }

        private static func refuse(_ reason: String) -> VPhoneSignError {
            .unsupportedEntitlements(reason)
        }

        mutating func read() throws -> [VPhoneSignEntitlements.Entry] {
            let entries = try document()
            if entries.count == 1, entries[0].key.utf8.elementsEqual("CF$UID".utf8), case .integer = entries[0].value {
                throw Self.refuse("a lone CF$UID libplist would read as a UID")
            }
            return entries
        }

        private mutating func document() throws -> [VPhoneSignEntitlements.Entry] {
            var inPlist = false
            while true {
                skipSpace()
                guard at < bytes.count else { break }
                try expect("<")
                if try skipMarkup() {
                    continue
                }
                let (name, empty) = try tag()
                switch name {
                case "plist":
                    guard !empty, !inPlist, stack.isEmpty, root == nil else {
                        throw Self.refuse("a second <plist> element")
                    }
                    inPlist = true
                case "/plist":
                    guard !empty, inPlist, root != nil else { throw Self.refuse("</plist> where no root was open") }
                    inPlist = false
                case _ where root != nil:
                    throw Self.refuse("an element after an empty root, which libplist reads into that root")
                case "dict", "array":
                    if empty {
                        try add(name == "dict" ? .dictionary([]) : .array([]))
                    } else {
                        try open(dictionary: name == "dict")
                    }
                case "/dict", "/array":
                    guard !empty,
                          let frame = stack.popLast(),
                          frame.isDictionary == (name == "/dict"),
                          frame.key == nil
                    else {
                        throw Self.refuse("<\(name)> closes a container that is not open, or a key without a value")
                    }
                    guard !stack.isEmpty else {
                        return frame.entries
                    }
                    try add(frame.isDictionary ? .dictionary(frame.entries) : .array(frame.values))
                case "key":
                    guard !empty, let top = stack.indices.last, stack[top].isDictionary, stack[top].key == nil else {
                        throw Self.refuse("a <key> outside a dictionary, or a second one in a row")
                    }
                    stack[top].key = try Self.string(text(closing: name, skippingSpace: false))
                case "string":
                    let string = try empty ? "" : Self.string(text(closing: name, skippingSpace: false))
                    try add(.string(string))
                case "integer":
                    guard !empty else { throw Self.refuse("an empty <integer/>") }
                    try add(.integer(Self.integer(text(closing: name, skippingSpace: true))))
                case "data":
                    let encoded = try empty ? "" : String(
                        decoding: text(closing: name, skippingSpace: true).filter { !Self.isSpace($0) },
                        as: UTF8.self,
                    )
                    guard let value = Data(base64Encoded: encoded), value.base64EncodedString() == encoded else {
                        throw Self.refuse("a <data> whose base64 does not read back the same")
                    }
                    try add(.data(value))
                case "true", "false":
                    guard try empty || text(closing: name, skippingSpace: true).isEmpty else {
                        throw Self.refuse("text inside <\(name)>")
                    }
                    try add(.boolean(name == "true"))
                default:
                    throw Self.refuse("<\(name)>, which this signer does not carry into DER")
                }
            }
            guard stack.isEmpty, !inPlist, let root else { throw Self.refuse("the document ends inside an element") }
            return root
        }

        private mutating func open(dictionary: Bool) throws {
            guard stack.count < Self.depth, stack.last.map({ !$0.isDictionary || $0.key != nil }) ?? dictionary else {
                throw Self.refuse("a container too deep, or a dictionary value without a key")
            }
            stack.append(Frame(isDictionary: dictionary))
        }

        private mutating func add(_ value: VPhoneSignEntitlements.Value) throws {
            guard let top = stack.indices.last else {
                guard value == .dictionary([]) else { throw Self.refuse("a root that is not a dictionary") }
                root = []
                return
            }
            if stack[top].isDictionary {
                guard let key = stack[top].key else { throw Self.refuse("a dictionary value without a key") }
                stack[top].key = nil
                stack[top].set(key, value)
            } else {
                stack[top].values.append(value)
            }
        }

        private mutating func tag() throws -> (name: String, empty: Bool) {
            let start = at
            while at < bytes.count, !" \t\r\n<>".utf8.contains(bytes[at]) {
                at += 1
            }
            var name = bytes[start ..< at]
            if at < bytes.count, bytes[at] != UInt8(ascii: ">") {
                guard name.elementsEqual("plist".utf8) else {
                    throw Self.refuse("attributes on <\(String(decoding: name, as: UTF8.self))>")
                }
                while at < bytes.count, bytes[at] != UInt8(ascii: "<"), bytes[at] != UInt8(ascii: ">") {
                    if bytes[at] == UInt8(ascii: "\"") {
                        at = try closingQuote()
                    }
                    at += 1
                }
            }
            try expect(">")
            let empty = bytes[at - 2] == UInt8(ascii: "/")
            if empty, name.last == UInt8(ascii: "/") {
                name = name.dropLast()
            }
            return (String(decoding: name, as: UTF8.self), empty)
        }

        private mutating func text(closing name: String, skippingSpace: Bool) throws -> ArraySlice<UInt8> {
            if skippingSpace {
                skipSpace()
            }
            guard let end = bytes[at...].firstIndex(of: UInt8(ascii: "<")) else {
                throw Self.refuse("<\(name)> is never closed")
            }
            let text = bytes[at ..< end]
            at = end + 1
            try expect("/" + name)
            skipSpace()
            try expect(">")
            return text
        }

        private mutating func skipMarkup() throws -> Bool {
            if bytes[at...].starts(with: "?".utf8) {
                try skip(past: "?>", quotes: true)
            } else if bytes[at...].starts(with: "!--".utf8) {
                at += 3
                try skip(past: "-->", quotes: false)
            } else if bytes[at...].starts(with: "!DOCTYPE".utf8) {
                at += 8
                while true {
                    guard at < bytes.count, bytes[at] != UInt8(ascii: "[") else {
                        throw Self.refuse("a DOCTYPE with an internal subset")
                    }
                    if bytes[at] == UInt8(ascii: "\"") {
                        at = try closingQuote()
                    } else if bytes[at] == UInt8(ascii: ">") {
                        at += 1
                        break
                    }
                    at += 1
                }
            } else if bytes[at...].starts(with: "!".utf8) {
                throw Self.refuse("CDATA or another declaration libplist joins its own way")
            } else {
                return false
            }
            return true
        }

        private mutating func skip(past terminator: String, quotes: Bool) throws {
            while at < bytes.count {
                if bytes[at...].starts(with: terminator.utf8) {
                    at += terminator.utf8.count
                    return
                }
                if quotes, bytes[at] == UInt8(ascii: "\"") {
                    at = try closingQuote()
                }
                at += 1
            }
            throw Self.refuse("markup that is never closed")
        }

        private func closingQuote() throws -> Int {
            guard let close = bytes[(at + 1)...].firstIndex(of: UInt8(ascii: "\"")) else {
                throw Self.refuse("a quote that is never closed")
            }
            return close
        }

        private mutating func expect(_ literal: String) throws {
            guard bytes[at...].starts(with: literal.utf8) else { throw Self.refuse("expected \(literal)") }
            at += literal.utf8.count
        }

        private mutating func skipSpace() {
            while at < bytes.count, Self.isSpace(bytes[at]) {
                at += 1
            }
        }

        private static func isSpace(_ byte: UInt8) -> Bool {
            [0x20, 0x09, 0x0A, 0x0D].contains(byte)
        }

        private static func integer(_ text: ArraySlice<UInt8>) throws -> VPhoneSignEntitlements.Integer {
            var body = text.drop { isSpace($0) }
            while let last = body.last, isSpace(last) {
                body = body.dropLast()
            }
            var isNegative = false
            if let sign = body.first, sign == UInt8(ascii: "-") || sign == UInt8(ascii: "+") {
                isNegative = sign == UInt8(ascii: "-")
                body = body.dropFirst().drop { isSpace($0) }
            }
            var radix = 10
            if body.count > 1, body.first == UInt8(ascii: "0") {
                let isHex = body.dropFirst().first.map { $0 | 0x20 == UInt8(ascii: "x") } == true
                radix = isHex ? 16 : 8
                body = body.dropFirst(isHex ? 2 : 1)
            }
            let digits = String(decoding: body, as: UTF8.self)
            guard !body.isEmpty, body.first != UInt8(ascii: "-"), body.first != UInt8(ascii: "+"),
                  let magnitude = UInt64(digits, radix: radix),
                  !isNegative || magnitude <= UInt64(Int64.max) + 1
            else {
                throw refuse("<integer>\(String(decoding: text, as: UTF8.self))</integer>, which libplist would read its own way")
            }
            return VPhoneSignEntitlements.Integer(
                raw: isNegative ? 0 &- magnitude : magnitude,
                isUnsigned: !isNegative && magnitude > UInt64(Int64.max),
            )
        }

        private static func string(_ text: ArraySlice<UInt8>) throws -> String {
            var bytes: [UInt8] = []
            var at = text.startIndex
            while at < text.endIndex {
                guard text[at] == UInt8(ascii: "&") else {
                    bytes.append(text[at])
                    at += 1
                    continue
                }
                guard let end = text[at...].firstIndex(of: UInt8(ascii: ";")) else {
                    throw refuse("an entity that is never closed")
                }
                let name = text[(at + 1) ..< end]
                switch String(decoding: name, as: UTF8.self) {
                case "amp": bytes.append(UInt8(ascii: "&"))
                case "lt": bytes.append(UInt8(ascii: "<"))
                case "gt": bytes.append(UInt8(ascii: ">"))
                case "quot": bytes.append(UInt8(ascii: "\""))
                case "apos": bytes.append(UInt8(ascii: "'"))
                default:
                    let hex = name.dropFirst().first.map { $0 | 0x20 == UInt8(ascii: "x") } == true
                    let digits = name.dropFirst(hex ? 2 : 1)
                    guard name.first == UInt8(ascii: "#"), name.count <= 8, !digits.isEmpty,
                          digits.allSatisfy({
                              (0x30 ... 0x39).contains($0)
                                  || hex && (0x61 ... 0x66).contains($0 | 0x20)
                          }),
                          let value = UInt32(String(decoding: digits, as: UTF8.self), radix: hex ? 16 : 10), value != 0,
                          let scalar = Unicode.Scalar(value)
                    else { throw refuse("an entity libplist matches by its first letters") }
                    bytes += Array(String(scalar).utf8)
                }
                at = end + 1
            }
            let string = String(decoding: bytes, as: UTF8.self)
            guard !bytes.contains(0), string.utf8.elementsEqual(bytes) else {
                throw refuse("a string with a NUL or a byte that is not UTF-8")
            }
            return string
        }
    }
}
