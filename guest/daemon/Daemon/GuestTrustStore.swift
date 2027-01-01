// SPDX-License-Identifier: GPL-3.0-or-later
import CryptoKit
import Darwin
import Foundation
import Security

enum GuestTrustStore {
    enum Domain {
        case user, admin
        var code: Int32 { self == .user ? 2 : 3 }
        var name: String { self == .user ? "user" : "admin" }
    }

    static let enumerationDomain = Domain.admin
    static let maxPEMBytes = 64 * 1024
    static let queue = DispatchQueue(label: "vphoned.trust-store")

    struct SPI {
        let forDomain: (Int32) -> OpaquePointer?
        let set: (OpaquePointer, SecCertificate) -> OSStatus
        let remove: (OpaquePointer, SecCertificate) -> OSStatus
        let copyAll: (OpaquePointer) -> (status: OSStatus, contents: CFArray?)
    }

    static func liveSPI() throws -> SPI {
        typealias ForDomainC = @convention(c) (Int32) -> OpaquePointer?
        typealias SetC = @convention(c) (OpaquePointer?, SecCertificate, CFTypeRef?) -> OSStatus
        typealias RemoveC = @convention(c) (OpaquePointer?, SecCertificate) -> OSStatus
        typealias CopyAllC = @convention(c) (OpaquePointer?, UnsafeMutablePointer<CFArray?>) -> OSStatus

        let rtldDefault = UnsafeMutableRawPointer(bitPattern: -2)
        func symbol(_ name: String) throws -> UnsafeMutableRawPointer {
            guard let pointer = dlsym(rtldDefault, name) else {
                throw GuestAPIError.operationFailed(
                    "The trust-store SPI \(name) could not be resolved via dlsym; this guest build does not export it.",
                    hint: "Confirm the guest links Security.framework's trust-store SPI.")
            }
            return pointer
        }
        let forDomain = unsafeBitCast(try symbol("SecTrustStoreForDomain"), to: ForDomainC.self)
        let set = unsafeBitCast(try symbol("SecTrustStoreSetTrustSettings"), to: SetC.self)
        let remove = unsafeBitCast(try symbol("SecTrustStoreRemoveCertificate"), to: RemoveC.self)
        let copyAll = unsafeBitCast(try symbol("SecTrustStoreCopyAll"), to: CopyAllC.self)
        return SPI(
            forDomain: { forDomain($0) },
            set: { set($0, $1, nil) },
            remove: { remove($0, $1) },
            copyAll: { store in
                var out: CFArray?
                let status = copyAll(store, &out)
                return (status, out)
            })
    }

    typealias SPIProvider = () throws -> SPI

    struct Anchor: Equatable {
        let der: Data
        let sha256: Data
    }

    static func anchor(fromPEM pem: String) throws -> (anchor: Anchor, certificate: SecCertificate) {
        let der = try derFromPEM(pem)
        guard let certificate = SecCertificateCreateWithData(nil, der as CFData) else {
            throw GuestAPIError.invalidRequest(
                "The CA is not a valid DER X.509 certificate.",
                hint: "Pass one PEM-encoded CA certificate.")
        }
        return (Anchor(der: der, sha256: Data(SHA256.hash(data: der))), certificate)
    }

    static func derFromPEM(_ pem: String) throws -> Data {
        let begin = "-----BEGIN CERTIFICATE-----"
        let end = "-----END CERTIFICATE-----"
        guard let beginRange = pem.range(of: begin),
              let endRange = pem.range(of: end, range: beginRange.upperBound ..< pem.endIndex)
        else {
            throw GuestAPIError.invalidRequest(
                "The CA is not PEM-encoded.",
                hint: "Pass a certificate wrapped in -----BEGIN CERTIFICATE----- / -----END CERTIFICATE-----.")
        }
        let base64 = pem[beginRange.upperBound ..< endRange.lowerBound].filter { !$0.isWhitespace }
        guard let der = Data(base64Encoded: base64), !der.isEmpty else {
            throw GuestAPIError.invalidRequest(
                "The CA PEM body is not valid base64.",
                hint: "Re-export the CA in PEM format.")
        }
        return der
    }

    static func findCertificate(sha256: Data,
                                store: OpaquePointer,
                                spi: SPI,
                                spiName: String) throws -> SecCertificate? {
        try enumerate(store, spi, spiName).last { Data(SHA256.hash(data: $0.der)) == sha256 }?.certificate
    }

    private static func enumerate(_ store: OpaquePointer,
                                  _ spi: SPI,
                                  _ spiName: String) throws -> [(der: Data, certificate: SecCertificate)] {
        let (status, contents) = spi.copyAll(store)
        if status == errSecParam { return [] }
        guard status == errSecSuccess else {
            throw GuestAPIError.operationFailed(
                "\(spiName) failed (OSStatus \(status)) enumerating the trust store.")
        }
        guard let elements = contents as? [Any] else { return [] }
        return try elements.map { element in
            guard let pair = element as? [Any], pair.count == 2, let der = pair[0] as? Data else {
                throw GuestAPIError.operationFailed(
                    "\(spiName) returned a malformed element (not a 2-item [certificate, settings] array) "
                        + "from the trust store.")
            }
            guard let certificate = SecCertificateCreateWithData(nil, der as CFData) else {
                throw GuestAPIError.operationFailed(
                    "\(spiName) returned an element with an undecodable certificate DER from the trust store.")
            }
            return (der, certificate)
        }
    }

    private static func storeHandle(_ spi: SPI, _ domain: Domain) throws -> OpaquePointer {
        guard let store = spi.forDomain(domain.code) else {
            throw GuestAPIError.operationFailed(
                "SecTrustStoreForDomain returned NULL for the \(domain.name) domain; the trust store is unavailable.")
        }
        return store
    }

    private static func contains(sha256: Data, store: OpaquePointer, spi: SPI, spiName: String) throws -> Bool {
        try findCertificate(sha256: sha256, store: store, spi: spi, spiName: spiName) != nil
    }

    @discardableResult
    static func install(pem: String, admin: Bool = false, resolveSPI: SPIProvider = liveSPI) throws -> (anchor: Anchor, domain: Domain) {
        try queue.sync {
            try validate(pem: pem)
            let (anchor, certificate) = try anchor(fromPEM: pem)
            let spi = try resolveSPI()
            let domain: Domain = admin ? .admin : .user

            let store = try storeHandle(spi, domain)

            let prePresent = try contains(sha256: anchor.sha256, store: store, spi: spi, spiName: "SecTrustStoreCopyAll")

            let setStatus = spi.set(store, certificate)

            func finishFailure(_ original: GuestAPIError, setStatus: OSStatus) throws -> Never {
                if !prePresent {
                    let removeStatus = spi.remove(store, certificate)
                    if removeStatus != errSecSuccess {
                        throw GuestAPIError.operationFailed(
                            "SecTrustStoreSetTrustSettings and SecTrustStoreRemoveCertificate both failed "
                                + "(OSStatus \(setStatus) and \(removeStatus)); the anchor may still be installed "
                                + "in the \(domain.name) trust store. Check with security.ca_list and clean up with "
                                + "security.ca_remove.")
                    }
                }
                throw original
            }

            let present: Bool
            do {
                present = try contains(sha256: anchor.sha256, store: store, spi: spi, spiName: "SecTrustStoreCopyAll")
            } catch let error as GuestAPIError {
                try finishFailure(error, setStatus: setStatus)
            }

            if setStatus == errSecSuccess && present {
                return (anchor, domain)
            }
            if setStatus != errSecSuccess {
                try finishFailure(
                    GuestAPIError.operationFailed(
                        "SecTrustStoreSetTrustSettings failed (OSStatus \(setStatus)); "
                            + "the CA was not installed in the \(domain.name) trust store."),
                    setStatus: setStatus)
            }
            try finishFailure(
                GuestAPIError.operationFailed(
                    "SecTrustStoreSetTrustSettings returned success but SecTrustStoreCopyAll shows the CA was not "
                        + "present in the \(domain.name) trust store after the write; the install did not take effect."),
                setStatus: setStatus)
        }
    }

    @discardableResult
    static func removeAnchor(sha256Hex hex: String, resolveSPI: SPIProvider = liveSPI) throws -> String {
        try queue.sync {
            guard hex == hex.lowercased(), let sha256 = sha256(fromHex: hex) else {
                throw GuestAPIError.invalidRequest(
                    "sha256 must be 64 lowercase hex characters; got '\(hex)'.",
                    hint: "Pass the sha256 shown by security.ca_list.")
            }
            let spi = try resolveSPI()
            let store = try storeHandle(spi, enumerationDomain)
            guard let certificate = try findCertificate(sha256: sha256, store: store, spi: spi,
                                                        spiName: "SecTrustStoreCopyAll") else {
                throw GuestAPIError.notFound(
                    "No installed CA has sha256 \(hex) in the trust store.",
                    hint: "Run security.ca_list to see installed CAs.")
            }
            let removeStatus = spi.remove(store, certificate)
            guard removeStatus == errSecSuccess else {
                throw GuestAPIError.operationFailed(
                    "SecTrustStoreRemoveCertificate failed (OSStatus \(removeStatus)) "
                        + "removing the CA from the trust store.")
            }
            if try contains(sha256: sha256, store: store, spi: spi, spiName: "SecTrustStoreCopyAll") {
                throw GuestAPIError.operationFailed(
                    "SecTrustStoreRemoveCertificate reported success but SecTrustStoreCopyAll still shows the CA "
                        + "in the trust store; the removal did not take effect.")
            }
            return hexString(sha256)
        }
    }

    static func list(resolveSPI: SPIProvider = liveSPI) throws -> [(sha256: Data, subject: String)] {
        try queue.sync {
            let spi = try resolveSPI()
            let store = try storeHandle(spi, enumerationDomain)
            return try enumerate(store, spi, "SecTrustStoreCopyAll").map {
                (Data(SHA256.hash(data: $0.der)), subjectSummary(fromCertificateDER: $0.der))
            }
        }
    }

    static func validate(pem: String) throws {
        let bytes = pem.utf8.count
        guard bytes <= maxPEMBytes else {
            throw GuestAPIError.invalidRequest(
                "The CA PEM is \(bytes) bytes, over the 64 KiB (\(maxPEMBytes)-byte) limit.",
                hint: "Install a single certificate under 64 KiB.")
        }
        let certificates = pem.components(separatedBy: "-----BEGIN CERTIFICATE-----").count - 1
        guard certificates <= 1 else {
            throw GuestAPIError.invalidRequest(
                "The CA PEM holds \(certificates) certificates; install exactly one.",
                hint: "Split the bundle and install the root CA alone.")
        }
    }

    static func sha256(fromHex hex: String) -> Data? {
        guard hex.count == 64, hex.allSatisfy(\.isHexDigit) else { return nil }
        var data = Data(capacity: 32)
        var index = hex.startIndex
        while index < hex.endIndex {
            let next = hex.index(index, offsetBy: 2)
            guard let byte = UInt8(hex[index ..< next], radix: 16) else { return nil }
            data.append(byte)
            index = next
        }
        return data
    }

    static func hexString(_ data: Data) -> String {
        data.map { String(format: "%02x", $0) }.joined()
    }

    static func subjectSummary(fromCertificateDER der: Data) -> String {
        guard let certificate = SecCertificateCreateWithData(nil, der as CFData),
              let summary = SecCertificateCopySubjectSummary(certificate) as String?
        else { return "" }
        return sanitize(summary: summary)
    }

    static func sanitize(summary: String) -> String {
        var sanitized = ""
        for scalar in summary.unicodeScalars {
            if scalar.value <= 0x1F || scalar.value == 0x7F {
                sanitized.append(" ")
            } else {
                sanitized.unicodeScalars.append(scalar)
            }
        }
        return sanitized
    }
}
