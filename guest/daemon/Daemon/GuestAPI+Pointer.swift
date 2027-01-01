// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import IcliKit
import VphonedNative

extension GuestAPI {
    private static func requirePointerInput() throws {
        let refusal = GuestPointerScroll.refusal(machine: cachedMachine) {
            let read = vp_ax_settings_get("assistive_touch") as? [String: Any]
            return (read?["features"] as? [String: Any])?["assistive_touch"] as? Bool
        }
        if let refusal {
            throw GuestAPIError.unavailable(refusal.message, hint: refusal.hint)
        }
    }

    private static let pointerLock = NSLock()
    private nonisolated(unsafe) static var lastPointerSequence: UInt64 = 0

    static func movePointer(_ point: GuestPointerScroll.Point, sequence: UInt64, buttons: Int32) throws {
        try requirePointerInput()
        pointerLock.lock()
        defer { pointerLock.unlock() }
        if sequence != 0 {
            guard sequence > lastPointerSequence else { return }
            lastPointerSequence = sequence
        }
        _ = try pointerMove(x: point.x, y: point.y, normalized: true, buttons: PointerButtons(rawValue: Int(buttons)))
    }

    static func scrollPointer(_ scroll: GuestPointerScroll.Scroll) throws {
        try requirePointerInput()
        pointerLock.lock()
        defer { pointerLock.unlock() }
        if let point = scroll.pointer {
            _ = try pointerMove(x: point.x, y: point.y, normalized: true)
        }
        guard let phase = ScrollPhase(rawValue: scroll.phase.rawValue) else {
            throw GuestAPIError.invalidRequest("phase must be began, changed, ended or cancelled")
        }
        _ = try pointerScroll(phase, dx: scroll.dx, dy: scroll.dy)
    }
}
