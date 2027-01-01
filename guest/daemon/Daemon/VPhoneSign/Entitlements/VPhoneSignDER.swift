// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum VPhoneDER {
    struct Element {
        let tag: UInt8
        let content: Data
        let encoded: Data
        let end: Int

        var isConstructed: Bool {
            tag & 0x20 != 0
        }
    }

    static func element(in data: Data, at index: Int) throws -> Element {
        guard data.holds(index, 2) else { throw VPhoneSignError.identityUnreadable("a DER element runs off the end") }
        let tag = data[index]
        var cursor = index + 1
        let first = data[cursor]
        cursor += 1
        var length = Int(first)
        if first & 0x80 != 0 {
            let count = Int(first & 0x7F)
            guard count > 0, count <= 4, data.holds(cursor, count) else {
                throw VPhoneSignError.identityUnreadable("a DER length this reader does not accept")
            }
            length = 0
            for _ in 0 ..< count {
                length = length << 8 | Int(data[cursor])
                cursor += 1
            }
        }
        guard data.holds(cursor, length) else {
            throw VPhoneSignError.identityUnreadable("a DER element claims \(length) bytes it does not have")
        }
        return Element(
            tag: tag,
            content: data.subdata(in: cursor ..< cursor + length),
            encoded: data.subdata(in: index ..< cursor + length),
            end: cursor + length,
        )
    }

    static func children(of content: Data) throws -> [Element] {
        var elements: [Element] = []
        var cursor = 0
        while cursor < content.count {
            let element = try element(in: content, at: cursor)
            elements.append(element)
            cursor = element.end
        }
        return elements
    }

    static func objectIdentifier(_ content: Data) -> String {
        guard let first = content.first else { return "" }
        var parts = ["\(first / 40)", "\(first % 40)"]
        var value = 0
        for byte in content.dropFirst() {
            value = value << 7 | Int(byte & 0x7F)
            if byte & 0x80 == 0 {
                parts.append("\(value)")
                value = 0
            }
        }
        return parts.joined(separator: ".")
    }

    static func integer(_ content: Data) throws -> Int {
        guard !content.isEmpty, content.count <= 8 else {
            throw VPhoneSignError.identityUnreadable("an INTEGER of \(content.count) bytes")
        }
        return content.reduce(0) { $0 << 8 | Int($1) }
    }

    static func encode(_ tag: UInt8, _ content: Data) -> Data {
        var out = Data([tag])
        if content.count < 0x80 {
            out.append(UInt8(content.count))
        } else {
            var length = Data()
            var value = content.count
            while value > 0 {
                length.insert(UInt8(value & 0xFF), at: 0)
                value >>= 8
            }
            out.append(0x80 | UInt8(length.count))
            out.append(length)
        }
        return out + content
    }

    static func sequence(_ elements: [Data]) -> Data {
        encode(0x30, elements.reduce(Data(), +))
    }

    static func setOf(_ elements: [Data]) -> Data {
        encode(0x31, elements.sorted { left, right in
            left.lexicographicallyPrecedes(right)
        }.reduce(Data(), +))
    }

    static func octetString(_ content: Data) -> Data {
        encode(0x04, content)
    }

    static func integer(_ value: Int) -> Data {
        var bytes: [UInt8] = []
        var value = value
        repeat {
            bytes.insert(UInt8(value & 0xFF), at: 0)
            value >>= 8
        } while value > 0
        if bytes[0] & 0x80 != 0 {
            bytes.insert(0, at: 0)
        }
        return encode(0x02, Data(bytes))
    }

    static func objectIdentifier(dotted: String) -> Data {
        let parts = dotted.split(separator: ".").compactMap { Int($0) }
        var content = Data([UInt8(parts[0] * 40 + parts[1])])
        for part in parts.dropFirst(2) {
            var chunk: [UInt8] = [UInt8(part & 0x7F)]
            var value = part >> 7
            while value > 0 {
                chunk.insert(UInt8(value & 0x7F) | 0x80, at: 0)
                value >>= 7
            }
            content.append(contentsOf: chunk)
        }
        return encode(0x06, content)
    }

    static func algorithm(_ oid: String, parameters: Data = Data([0x05, 0x00])) -> Data {
        sequence([objectIdentifier(dotted: oid), parameters])
    }

    static func utcTime(_ date: Date) -> Data {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        let parts = calendar.dateComponents([.year, .month, .day, .hour, .minute, .second], from: date)
        let text = String(
            format: "%02d%02d%02d%02d%02d%02dZ",
            parts.year! % 100,
            parts.month!,
            parts.day!,
            parts.hour!,
            parts.minute!,
            parts.second!,
        )
        return encode(0x17, Data(text.utf8))
    }

    enum OID {
        static let data = "1.2.840.113549.1.7.1"
        static let signedData = "1.2.840.113549.1.7.2"
        static let encryptedData = "1.2.840.113549.1.7.6"
        static let contentType = "1.2.840.113549.1.9.3"
        static let messageDigest = "1.2.840.113549.1.9.4"
        static let signingTime = "1.2.840.113549.1.9.5"
        static let sha256 = "2.16.840.1.101.3.4.2.1"
        static let sha1 = "1.3.14.3.2.26"
        static let rsaEncryption = "1.2.840.113549.1.1.1"
        static let sha256WithRSA = "1.2.840.113549.1.1.11"
        static let pbes2 = "1.2.840.113549.1.5.13"
        static let pbkdf2 = "1.2.840.113549.1.5.12"
        static let hmacWithSHA1 = "1.2.840.113549.2.7"
        static let hmacWithSHA224 = "1.2.840.113549.2.8"
        static let hmacWithSHA256 = "1.2.840.113549.2.9"
        static let hmacWithSHA384 = "1.2.840.113549.2.10"
        static let hmacWithSHA512 = "1.2.840.113549.2.11"
        static let aes128CBC = "2.16.840.1.101.3.4.1.2"
        static let aes192CBC = "2.16.840.1.101.3.4.1.22"
        static let aes256CBC = "2.16.840.1.101.3.4.1.42"
        static let certBag = "1.2.840.113549.1.12.10.1.3"
        static let keyBag = "1.2.840.113549.1.12.10.1.1"
        static let shroudedKeyBag = "1.2.840.113549.1.12.10.1.2"
        static let x509Certificate = "1.2.840.113549.1.9.22.1"
        static let commonName = "2.5.4.3"
        static let organizationalUnit = "2.5.4.11"
        static let hashAgility = "1.2.840.113635.100.9.1"
        static let hashAgilityV2 = "1.2.840.113635.100.9.2"
    }
}
