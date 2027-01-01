// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum GuestPointerScroll {
    enum Phase: String, CaseIterable {
        case began
        case changed
        case ended
        case cancelled
    }

    struct Point: Equatable {
        var x: Double
        var y: Double
    }

    struct Scroll: Equatable {
        var phase: Phase
        var dx: Double
        var dy: Double
        var pointer: Point?
    }

    struct Problem: Error, Equatable {
        let message: String
    }

    struct Refusal: Equatable {
        let message: String
        let hint: String
    }

    static func refusal(machine: String, assistiveTouch: () -> Bool?) -> Refusal? {
        if machine.hasPrefix("iPad") { return nil }
        guard machine.hasPrefix("iPhone") else {
            return Refusal(message: "this guest does not take pointer input", hint: "Use input.tap and input.swipe")
        }
        if assistiveTouch() == true { return nil }
        return Refusal(
            message: "iOS ignores pointer input while AssistiveTouch is off or unreadable",
            hint: "Call accessibility.set with feature assistive_touch and value true, or use input.tap and input.swipe",
        )
    }

    static let maximumDelta = 10000.0

    static func point(_ params: [String: Any]) throws(Problem) -> Point {
        guard let x = number(params["x"]), let y = number(params["y"]),
              (0 ... 1).contains(x), (0 ... 1).contains(y)
        else {
            throw Problem(message: "x and y must be numbers within 0...1")
        }
        return Point(x: x, y: y)
    }

    static let maximumSequence: UInt64 = 1 << 53

    static func sequence(_ params: [String: Any]) throws(Problem) -> UInt64 {
        guard let value = params["seq"] else { return 0 }
        guard let sequence = number(value), sequence >= 0, sequence <= Double(maximumSequence),
              sequence.rounded() == sequence
        else {
            throw Problem(message: "seq must be a whole number within 0...\(maximumSequence)")
        }
        return UInt64(sequence)
    }

    static func buttons(_ params: [String: Any]) throws(Problem) -> Int32 {
        guard let value = params["buttons"] else { return 0 }
        guard let buttons = number(value), (0 ... 7).contains(buttons), buttons.rounded() == buttons else {
            throw Problem(message: "buttons must be a whole number within 0...7")
        }
        return Int32(buttons)
    }

    static func scroll(_ params: [String: Any]) throws(Problem) -> Scroll {
        guard let name = params["phase"] as? String, let phase = Phase(rawValue: name) else {
            throw Problem(message: "phase must be began, changed, ended or cancelled")
        }
        var deltas: [Double] = []
        for key in ["dx", "dy"] {
            guard let value = params[key] else {
                deltas.append(0)
                continue
            }
            guard let delta = number(value), abs(delta) <= maximumDelta else {
                throw Problem(message: "\(key) must be a number within ±\(Int(maximumDelta))")
            }
            deltas.append(delta)
        }
        var pointer: Point?
        if params["x"] != nil || params["y"] != nil {
            pointer = try point(params)
        }
        return Scroll(phase: phase, dx: deltas[0], dy: deltas[1], pointer: pointer)
    }

    private static func number(_ value: Any?) -> Double? {
        guard let number = value as? NSNumber, CFGetTypeID(number) != CFBooleanGetTypeID() else {
            return nil
        }
        let double = number.doubleValue
        return double.isFinite ? double : nil
    }
}
