// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <Foundation/Foundation.h>
#include "VPhoneHingeSweep.h"
#include <math.h>

#define VP_HINGE_DOMAIN "com.apple.backboardd"
#define VP_HINGE_CONFIGURATION "VPhoneHingeAngle"
#define VP_HINGE_STATUS "VPhoneHingeStatus"
#define VP_HINGE_LATEST "VPhoneHingeLatest"
#define VP_HINGE_NOTIFICATION "com.vphone.motion.hinge.changed"
#define VP_HINGE_SAMPLE_NOTIFICATION "com.vphone.motion.hinge.sample"
#define VP_HINGE_ACK_NOTIFICATION "com.vphone.motion.hinge.ack"

#define VP_HINGE_BOOK_ANGLE 100.0
#define VP_HINGE_CLOSED_MAX_DEGREES 5.0
#define VP_HINGE_OPEN_FLAT_MIN_DEGREES 170.0
#define VP_HINGE_SWEEP_MS 10.03
#define VP_HINGE_OPEN_DEFAULT_MS 600.0
#define VP_HINGE_CLOSE_DEFAULT_MS 800.0
#define VP_HINGE_REPUSH_SECONDS 2

static inline int32_t VPhoneHingeStateForAngle(double angle) {
    if (angle < VP_HINGE_CLOSED_MAX_DEGREES)
        return 1;
    if (angle >= VP_HINGE_OPEN_FLAT_MIN_DEGREES)
        return 3;
    return 2;
}

typedef struct {
    BOOL enabled;
    BOOL enumerated;
    int32_t phase;
    int32_t state;
    int32_t orientation;
    double angle;
    double velocity;
} VPhoneHingeLiveSample;

#define VP_HINGE_SAMPLE_SEEDED_BIT (1ULL << 63)
#define VP_HINGE_SAMPLE_ENABLED_BIT (1ULL << 62)
#define VP_HINGE_SAMPLE_ENUMERATED_BIT (1ULL << 61)

static inline uint64_t VPhoneHingeSamplePack(VPhoneHingeLiveSample sample) {
    double clampedAngle = isfinite(sample.angle) ? fmin(180.0, fmax(0.0, sample.angle)) : 0.0;
    double clampedVelocity = isfinite(sample.velocity) ? fmin(100000.0, fmax(-100000.0, sample.velocity)) : 0.0;
    uint32_t angleCenti = (uint32_t)llround(clampedAngle * 100.0);
    int32_t velocityCenti = (int32_t)llround(clampedVelocity * 100.0);
    uint64_t orientation = (uint64_t)(sample.orientation >= 0 && sample.orientation <= 6 ? sample.orientation : 0);
    uint64_t hingeState = (uint64_t)(sample.state >= 0 && sample.state <= 4 ? sample.state : 0);
    uint64_t phase = (uint64_t)(sample.phase >= 0 && sample.phase <= 3 ? sample.phase : 0);
    return VP_HINGE_SAMPLE_SEEDED_BIT |
           (sample.enabled ? VP_HINGE_SAMPLE_ENABLED_BIT : 0ULL) |
           (sample.enumerated ? VP_HINGE_SAMPLE_ENUMERATED_BIT : 0ULL) |
           ((orientation & 0x7ULL) << 58) |
           ((hingeState & 0x7ULL) << 55) |
           ((phase & 0x3ULL) << 53) |
           (((uint64_t)angleCenti & 0x1FFFFFULL) << 32) |
           (uint64_t)(uint32_t)velocityCenti;
}

static inline BOOL VPhoneHingeSampleUnpack(uint64_t packed, VPhoneHingeLiveSample *out) {
    if ((packed & VP_HINGE_SAMPLE_SEEDED_BIT) == 0)
        return NO;
    uint32_t angleCenti = (uint32_t)((packed >> 32) & 0x1FFFFFULL);
    if (angleCenti > 18000U)
        return NO;
    int32_t velocityCenti = (int32_t)(uint32_t)(packed & 0xFFFFFFFFULL);
    if (out) {
        *out = (VPhoneHingeLiveSample){
            .enabled = (packed & VP_HINGE_SAMPLE_ENABLED_BIT) != 0,
            .enumerated = (packed & VP_HINGE_SAMPLE_ENUMERATED_BIT) != 0,
            .orientation = (int32_t)((packed >> 58) & 0x7ULL),
            .state = (int32_t)((packed >> 55) & 0x7ULL),
            .phase = (int32_t)((packed >> 53) & 0x3ULL),
            .angle = (double)angleCenti / 100.0,
            .velocity = (double)velocityCenti / 100.0,
        };
    }
    return YES;
}

static inline uint64_t VPhoneHingeAckPack(int32_t pid, double angle, uint16_t generation) {
    double clampedAngle = isfinite(angle) ? fmin(180.0, fmax(0.0, angle)) : 0.0;
    uint32_t angleCenti = (uint32_t)llround(clampedAngle * 100.0);
    return (((uint64_t)(uint32_t)pid) << 32) |
           (((uint64_t)(angleCenti & 0xFFFFU)) << 16) |
           (uint64_t)generation;
}

static inline BOOL VPhoneHingeAckUnpack(uint64_t packed, int32_t *pid, double *angle, uint16_t *generation) {
    if (packed == 0)
        return NO;
    uint32_t angleCenti = (uint32_t)((packed >> 16) & 0xFFFFU);
    if (angleCenti > 18000U)
        return NO;
    if (pid)
        *pid = (int32_t)(uint32_t)(packed >> 32);
    if (angle)
        *angle = (double)angleCenti / 100.0;
    if (generation)
        *generation = (uint16_t)(packed & 0xFFFFU);
    return YES;
}

typedef struct {
    BOOL enabled;
    BOOL sweep;
    double angle;
    double durationMs;
    int32_t profile;
    int32_t orientation;
    BOOL quiet;
} VPhoneHingeState;

static inline BOOL VPhoneHingeNumber(id value) {
    return [value isKindOfClass:NSNumber.class] &&
           CFGetTypeID((__bridge CFTypeRef)value) != CFBooleanGetTypeID();
}

static inline BOOL VPhoneHingeDecode(id value, VPhoneHingeState *state) {
    *state = (VPhoneHingeState){0};
    if (![value isKindOfClass:NSDictionary.class])
        return NO;
    id enabled = value[@"enabled"];
    if (![enabled isKindOfClass:NSNumber.class] ||
        CFGetTypeID((__bridge CFTypeRef)enabled) != CFBooleanGetTypeID())
        return NO;
    id angle = value[@"angle"];
    if (!VPhoneHingeNumber(angle))
        return NO;
    double degrees = [angle doubleValue];
    if (!isfinite(degrees) || degrees < 0 || degrees > 180)
        return NO;
    double duration = -1;
    if (value[@"duration_ms"] != nil) {
        if (!VPhoneHingeNumber(value[@"duration_ms"]))
            return NO;
        duration = [value[@"duration_ms"] doubleValue];
        if (!isfinite(duration) || duration < -1 || duration > 10000)
            return NO;
    }
    int32_t profile = VPhoneHingeProfileContinuous;
    if (value[@"profile"] != nil) {
        if (!VPhoneHingeNumber(value[@"profile"]))
            return NO;
        profile = [value[@"profile"] intValue];
        if (profile != VPhoneHingeProfileContinuous && profile != VPhoneHingeProfileFade)
            return NO;
    }
    BOOL sweep = NO;
    if (value[@"sweep"] != nil) {
        id sweepValue = value[@"sweep"];
        if (![sweepValue isKindOfClass:NSNumber.class] ||
            CFGetTypeID((__bridge CFTypeRef)sweepValue) != CFBooleanGetTypeID())
            return NO;
        sweep = [sweepValue boolValue];
    }
    int32_t orientation = 0;
    if (value[@"orientation"] != nil) {
        if (!VPhoneHingeNumber(value[@"orientation"]))
            return NO;
        orientation = [value[@"orientation"] intValue];
        if (orientation < 0 || orientation > 6 || orientation != [value[@"orientation"] doubleValue])
            return NO;
    }
    id quietValue = value[@"quiet"];
    if (quietValue != nil && (![quietValue isKindOfClass:NSNumber.class] ||
                              CFGetTypeID((__bridge CFTypeRef)quietValue) != CFBooleanGetTypeID()))
        return NO;
    *state = (VPhoneHingeState){
        [enabled boolValue], sweep, degrees, duration, profile, orientation, [quietValue boolValue],
    };
    return YES;
}

static inline NSDictionary *VPhoneHingeEncode(VPhoneHingeState state) {
    NSMutableDictionary *encoded = [@{
        @"enabled": @(state.enabled),
        @"sweep": @(state.sweep),
        @"angle": @(state.angle),
        @"duration_ms": @(state.durationMs),
        @"profile": @(state.profile),
    } mutableCopy];
    if (state.orientation)
        encoded[@"orientation"] = @(state.orientation);
    if (state.quiet)
        encoded[@"quiet"] = @YES;
    return encoded;
}

static inline uint64_t VPhoneHingeInterval(id value) {
    if (!VPhoneHingeNumber(value))
        return 0;
    double interval = [value doubleValue];
    if (!isfinite(interval) || interval <= 0)
        return 0;
    return (uint64_t)fmin(1000000, fmax(5000, interval));
}
