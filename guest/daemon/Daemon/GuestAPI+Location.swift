// SPDX-License-Identifier: GPL-3.0-or-later
import CoreLocation
import Foundation
import ObjectiveC

extension GuestAPI {
    static func locationServices() -> [String: Any] {
        let enabled: Bool = CLLocationManager.locationServicesEnabled()
        return ["enabled": enabled]
    }

    static func setLocationServices(_ enabled: Bool) throws -> [String: Any] {
        let selector = NSSelectorFromString("setLocationServicesEnabled:")
        guard let method = class_getClassMethod(CLLocationManager.self, selector) else {
            throw GuestAPIError.unavailable("setLocationServicesEnabled: unavailable")
        }
        typealias Setter = @convention(c) (AnyClass, Selector, Bool) -> Void
        let setter = unsafeBitCast(method_getImplementation(method), to: Setter.self)
        setter(CLLocationManager.self, selector, enabled)
        var state: Bool = CLLocationManager.locationServicesEnabled()
        for _ in 0 ..< 20 where state != enabled {
            Thread.sleep(forTimeInterval: 0.1)
            state = CLLocationManager.locationServicesEnabled()
        }
        guard state == enabled else {
            throw GuestAPIError.operationFailed("Location Services did not change to \(enabled) (now \(state))")
        }
        return ["enabled": state]
    }
}
