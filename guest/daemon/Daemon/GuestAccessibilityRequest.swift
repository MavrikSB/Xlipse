// SPDX-License-Identifier: GPL-3.0-or-later
import CoreFoundation
import Foundation

enum GuestAccessibilityRequest {
    static let boolFeatures = ["voiceover", "assistive_touch", "switch_control", "reduce_motion", "full_keyboard_access"]
    static let textSizes = ["xs", "s", "m", "l", "xl", "xxl", "xxxl", "ax1", "ax2", "ax3", "ax4", "ax5"]
    static var features: [String] { boolFeatures + ["text_size"] }

    private static func checkedFeature(_ value: Any?) throws -> String {
        guard let feature = value as? String, features.contains(feature) else {
            throw GuestAPIError.invalidRequest("feature must be one of \(features.joined(separator: ", "))")
        }
        return feature
    }

    static func get(_ params: [String: Any]) throws -> String? {
        guard let feature = params["feature"] else { return nil }
        return try checkedFeature(feature)
    }

    static func set(_ params: [String: Any]) throws -> (feature: String, value: Any) {
        let feature = try checkedFeature(params["feature"])
        let value = params["value"]
        if feature == "text_size" {
            guard let name = value as? String, textSizes.contains(name) else {
                throw GuestAPIError.invalidRequest("value for text_size must be one of \(textSizes.joined(separator: ", "))")
            }
            return (feature, name)
        }
        guard let flag = value as? NSNumber, CFGetTypeID(flag) == CFBooleanGetTypeID() else {
            throw GuestAPIError.invalidRequest("value for \(feature) must be true or false")
        }
        return (feature, flag)
    }

    static func preConfirmation(feature: String, value: Any) -> (domain: String, key: String, value: Any)? {
        guard let flag = value as? NSNumber, CFGetTypeID(flag) == CFBooleanGetTypeID(), flag.boolValue else { return nil }
        switch feature {
        case "switch_control": return ("com.apple.AssistiveTouch", "AXSAssistiveTouchSwitchUsageConfirmedPreference", true)
        case "voiceover": return ("com.apple.Accessibility", "VoiceOverTouchUsageConfirmed", 1)
        default: return nil
        }
    }

    static func apply(
        feature: String,
        value: Any,
        available: () throws -> Void,
        write: (_ domain: String, _ key: String, _ value: Any) throws -> Void,
        set: () throws -> [String: Any],
    ) throws -> [String: Any] {
        try available()
        if let confirmation = preConfirmation(feature: feature, value: value) {
            do {
                try write(confirmation.domain, confirmation.key, confirmation.value)
            } catch {
                throw GuestAPIError.operationFailed("\(feature): pre-confirm write failed: \(error)")
            }
        }
        return try set()
    }

    static func result(_ native: [String: Any]?) throws -> [String: Any] {
        guard let native else { throw GuestAPIError.operationFailed("Native accessibility settings call returned nothing") }
        guard let code = native["error"] as? String else { return native }
        let message = native["message"] as? String ?? code
        switch code {
        case "invalid_request": throw GuestAPIError.invalidRequest(message)
        case "unavailable": throw GuestAPIError.unavailable(message)
        default: throw GuestAPIError.operationFailed(message)
        }
    }
}
