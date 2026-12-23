// SPDX-License-Identifier: GPL-3.0-or-later
#import <CoreLocation/CoreLocation.h>
#import <ExternalAccessory/ExternalAccessory.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include "host-fix.h"



@interface CLSimulationManager : NSObject
@property(nonatomic) unsigned char locationRepeatBehavior;
- (void)clearSimulatedLocations;
- (void)appendSimulatedLocation:(CLLocation*)location;
- (void)flush;
- (void)startLocationSimulation;
- (void)stopLocationSimulation;
@end




static const unsigned char kRepeatOnce = 2;

@interface CLLocationManager (Private)
+ (void)setLocationServicesEnabled:(BOOL)enabled;
@end


@interface EAAccessory (Location)
- (BOOL)supportsLocation;
@end

static const char kEnabledMark[] = "/private/var/db/idroid-location-enabled";


struct __attribute__((packed)) Fix {
  double latitude, longitude;
  float altitude, horizontal_accuracy, vertical_accuracy, speed, course;
};
struct __attribute__((packed)) Value {
  uint32_t generation, zero;
  int64_t age_ms;
  struct Fix fix;
};
_Static_assert(sizeof(struct Value) == 52, "net.idroid.location's layout");

static BOOL read_fix(struct Value* v) {
  size_t len = sizeof *v;
  return sysctlbyname("net.idroid.location", v, &len, NULL, 0) == 0 && len == sizeof *v;
}

static BOOL wait_fix(uint32_t seen_gen, int32_t timeout_ms, struct Value* v) {
  memset(v, 0, sizeof *v);
  uint32_t req[2] = {seen_gen, (uint32_t)timeout_ms};
  size_t len = sizeof *v;
  if (sysctlbyname("net.idroid.location.wait", v, &len, req, sizeof req) != 0) return NO;
  if (len != sizeof *v || v->generation == 0) {

    errno = ENOTSUP;
    return NO;
  }
  return YES;
}

static void enable_once(void) {
  if (access(kEnabledMark, F_OK) == 0) return;
  if (![CLLocationManager locationServicesEnabled] &&
      [CLLocationManager respondsToSelector:@selector(setLocationServicesEnabled:)]) {
    [CLLocationManager setLocationServicesEnabled:YES];
    NSLog(@"idroid-location: Location Services switched on (%s)",
          [CLLocationManager locationServicesEnabled] ? "they are" : "they still read off");
  }
  int fd = open(kEnabledMark, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
  if (fd >= 0) close(fd);
}

static CLLocation* location_of(const struct Value* v) {
  const struct Fix* f = &v->fix;
  CLLocationCoordinate2D c = CLLocationCoordinate2DMake(f->latitude, f->longitude);
  const BOOL has_altitude = isfinite(f->altitude);
  NSDate* when = [NSDate dateWithTimeIntervalSinceNow:-(double)(v->age_ms > 0 ? v->age_ms : 0) / 1000.0];
  return [[CLLocation alloc] initWithCoordinate:c
                                       altitude:has_altitude ? f->altitude : 0
                             horizontalAccuracy:f->horizontal_accuracy
                               verticalAccuracy:has_altitude && f->vertical_accuracy > 0 ? f->vertical_accuracy : -1
                                         course:f->course >= 0 ? f->course : -1
                                          speed:f->speed >= 0 ? f->speed : -1
                                      timestamp:when];
}



static CLSimulationManager* simulation;
static struct HostFixState host;
static BOOL receiver;
static NSTimer* resume_timer;

static void send_fix(const struct Value* v, BOOL resuming) {
  BOOL first = !host.sent;
  struct HostFixAction action = host_fix(&host, v->generation, v->age_ms, receiver || resume_timer, resuming);
  if (action.initialize) enable_once();
  if (!action.simulate) {
    if (first && v->generation && v->age_ms > kMaxFirstAgeMs)
      NSLog(@"idroid-location: the host's fix is %lld s old: waiting for a newer one", (long long)(v->age_ms / 1000));
    return;
  }
  if (first) {
    [simulation stopLocationSimulation];
    NSLog(@"idroid-location: the first fix (accuracy %.0f m): simulating it", v->fix.horizontal_accuracy);
  }
  [simulation clearSimulatedLocations];

  if ([simulation respondsToSelector:@selector(setLocationRepeatBehavior:)])
    simulation.locationRepeatBehavior = kRepeatOnce;
  [simulation appendSimulatedLocation:location_of(v)];
  [simulation flush];
  [simulation startLocationSimulation];
}

static void update_receivers(NSArray<EAAccessory*>* accessories) {
  BOOL present = NO;
  for (EAAccessory* accessory in accessories) {
    if ([accessory respondsToSelector:@selector(supportsLocation)] && accessory.supportsLocation) {
      present = YES;
      break;
    }
  }
  if (receiver == present) return;
  receiver = present;
  if (present) {
    BOOL simulating = host.sent && !resume_timer;
    [resume_timer invalidate];
    resume_timer = nil;
    if (simulating) {
      [simulation stopLocationSimulation];
      [simulation clearSimulatedLocations];
    }
    NSLog(@"idroid-location: GPS accessory connected");
  } else {




    resume_timer = [NSTimer scheduledTimerWithTimeInterval:2 repeats:NO block:^(NSTimer* timer) {
      if (timer != resume_timer) return;
      resume_timer = nil;
      struct Value v;
      if (read_fix(&v)) send_fix(&v, YES);
    }];
  }
}

static void watch_fixes(void) {
  uint32_t wait_gen = 0;
  BOOL said_waiting = NO;
  BOOL use_wait = YES;
  for (;;) {
    @autoreleasepool {
      struct Value v;
      errno = 0;
      if (use_wait ? wait_fix(wait_gen, -1, &v) : read_fix(&v)) {
        if (wait_gen != v.generation) {
          wait_gen = v.generation;
          dispatch_sync(dispatch_get_main_queue(), ^{ send_fix(&v, NO); });
        }
      } else {
        if (use_wait && errno != EAGAIN && errno != EINTR) use_wait = NO;
        if (!wait_gen && !said_waiting && errno != EAGAIN && errno != EINTR && errno != ENOTSUP) {
          if (errno == ENOENT) NSLog(@"idroid-location: no fix from the host yet");
          else NSLog(@"idroid-location: cannot read the host's fix: %s", strerror(errno));
          said_waiting = YES;
        }
      }
    }
    if (!use_wait) sleep(1);
  }
}

int main(void) {
  @autoreleasepool {
    if (!dlopen("/System/Library/Frameworks/CoreLocation.framework/CoreLocation", RTLD_NOW)) {
      NSLog(@"idroid-location: no CoreLocation");
      return 0;
    }
    Class manager_class = NSClassFromString(@"CLSimulationManager");
    if (!manager_class || ![manager_class instancesRespondToSelector:@selector(appendSimulatedLocation:)]) {
      NSLog(@"idroid-location: this CoreLocation has no CLSimulationManager");
      return 0;
    }
    simulation = [manager_class new];
    EAAccessoryManager* manager = EAAccessoryManager.sharedAccessoryManager;
    for (NSString* name in @[EAAccessoryDidConnectNotification, EAAccessoryDidDisconnectNotification]) {
      [NSNotificationCenter.defaultCenter addObserverForName:name object:nil queue:NSOperationQueue.mainQueue
                                                 usingBlock:^(__unused NSNotification* note) {
        update_receivers(manager.connectedAccessories);
      }];
    }
    [manager registerForLocalNotifications];
    update_receivers(manager.connectedAccessories);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ watch_fixes(); });
    [NSRunLoop.mainRunLoop run];
    return 1;
  }
}
