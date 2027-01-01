// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum GuestSecurityCADispatch {
    static func install(_ params: [String: Any],
                        resolveSPI: GuestTrustStore.SPIProvider = GuestTrustStore.liveSPI) throws -> [String: Any] {
        let result = try GuestTrustStore.install(pem: requiredString(params, "pem"),
                                                 admin: optionalBool(params, "admin"),
                                                 resolveSPI: resolveSPI)
        return ["sha256": GuestTrustStore.hexString(result.anchor.sha256),
                "subject": GuestTrustStore.subjectSummary(fromCertificateDER: result.anchor.der),
                "domain": result.domain.name]
    }

    static func remove(_ params: [String: Any],
                       resolveSPI: GuestTrustStore.SPIProvider = GuestTrustStore.liveSPI) throws -> [String: Any] {
        let sha256 = try GuestTrustStore.removeAnchor(sha256Hex: requiredString(params, "sha256"), resolveSPI: resolveSPI)
        return ["removed": true, "sha256": sha256]
    }

    static func list(resolveSPI: GuestTrustStore.SPIProvider = GuestTrustStore.liveSPI) throws -> [String: Any] {
        ["anchors": try GuestTrustStore.list(resolveSPI: resolveSPI).map {
            ["sha256": GuestTrustStore.hexString($0.sha256), "subject": $0.subject]
        }]
    }

    private static func requiredString(_ params: [String: Any], _ key: String) throws -> String {
        guard let value = params[key] as? String, !value.isEmpty else {
            throw GuestAPIError.invalidRequest("\(key) is required", hint: "Pass \(key) as a non-empty string")
        }
        return value
    }

    private static func optionalBool(_ params: [String: Any], _ key: String) throws -> Bool {
        guard let raw = params[key] else { return false }
        guard let number = raw as? NSNumber, CFGetTypeID(number) == CFBooleanGetTypeID() else {
            throw GuestAPIError.invalidRequest("\(key) must be a boolean", hint: "Pass \(key) as true or false")
        }
        return number.boolValue
    }
}
