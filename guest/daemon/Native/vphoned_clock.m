// SPDX-License-Identifier: GPL-3.0-or-later

#import "Include/VphonedNative.h"

#include <dlfcn.h>
#include <stdatomic.h>

static dispatch_queue_t gCoreTimeQueue;
static _Atomic bool gCoreTimeInFlight;
static bool (*pIsAutomaticTimeEnabled)(void);
static void (*pSetAutomaticTimeEnabled)(bool);
static void (*pSetSourceTime)(CFStringRef, CFAbsoluteTime, CFTimeInterval);

static void loadCoreTime(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dispatch_queue_attr_t attr = dispatch_queue_attr_make_with_qos_class(
            DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0);
        gCoreTimeQueue = dispatch_queue_create("com.vphone.vphoned.coretime", attr);
        void *coreTime = dlopen("/System/Library/PrivateFrameworks/CoreTime.framework/CoreTime", RTLD_NOW);
        if (coreTime) {
            pIsAutomaticTimeEnabled = dlsym(coreTime, "TMIsAutomaticTimeEnabled");
            pSetAutomaticTimeEnabled = dlsym(coreTime, "TMSetAutomaticTimeEnabled");
            pSetSourceTime = dlsym(coreTime, "TMSetSourceTime");
        }
    });
}

static BOOL runWithin(int64_t seconds, dispatch_block_t work) {
    loadCoreTime();
    bool expected = false;
    if (!atomic_compare_exchange_strong(&gCoreTimeInFlight, &expected, true)) {
        return NO;
    }
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(gCoreTimeQueue, ^{
        work();
        atomic_store(&gCoreTimeInFlight, false);
        dispatch_semaphore_signal(done);
    });
    return dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, seconds * NSEC_PER_SEC)) == 0;
}

int vp_clock_automatic(void) {
    loadCoreTime();
    if (!pIsAutomaticTimeEnabled) return -1;
    __block bool enabled = false;
    if (!runWithin(3, ^{ enabled = pIsAutomaticTimeEnabled(); })) return -2;
    return enabled ? 1 : 0;
}

int vp_clock_set_automatic(bool enabled) {
    loadCoreTime();
    if (!pSetAutomaticTimeEnabled) return -1;
    if (!runWithin(3, ^{ pSetAutomaticTimeEnabled(enabled); })) return -2;
    return 0;
}

int vp_clock_offer(double unixTime, double uncertainty) {
    loadCoreTime();
    if (!pSetSourceTime) return -1;
    CFAbsoluteTime time = unixTime - kCFAbsoluteTimeIntervalSince1970;
    if (!runWithin(3, ^{ pSetSourceTime(CFSTR("NTP"), time, uncertainty); })) return -2;
    return 0;
}
