// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit
import VphonedNative

extension GuestAPI {
    static func executeElement(_ m: InterfaceMethod, _ params: [String: Any]) throws -> [String: Any] {
        let operation: GuestElementRequest.Operation = switch m {
        case .uiElementActivate: .activate
        case .uiElementFocus: .focus
        case .uiElementSetValue: .setValue
        default: .attributes
        }
        let request = try GuestElementRequest.build(operation, params)
        let pid = try verifiedForeground().pid
        let native = vp_ax_element(Int32(pid), request.selector, request.operation)
        return try GuestElementRequest.result(native as? [String: Any])
    }
}
