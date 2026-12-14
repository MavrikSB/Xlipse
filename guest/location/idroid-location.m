// SPDX-License-Identifier: GPL-3.0-or-later

#import <CoreLocation/CoreLocation.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

@interface CLSimulationManager : NSObject
- (void)clearSimulatedLocations;
- (void)appendSimulatedLocation:(CLLocation*)location;
- (void)flush;
- (void)startLocationSimulation;
- (void)stopLocationSimulation;
@end

@interface CLLocationManager (Private)
+ (void)setLocationServicesEnabled:(BOOL)enabled;
@end

static const char kEnabledMark[] = "/private/var/db/idroid-location-enabled";
static const int64_t kMaxFirstAgeMs = 2 * 60 * 1000;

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
    CLSimulationManager* simulation = [manager_class new];
    uint32_t sent = 0, stale = 0;
    BOOL said_waiting = NO;
    for (;;) {
      @autoreleasepool {
        struct Value v;
        errno = 0;
        const BOOL have = read_fix(&v);
        if (have && !sent && v.age_ms > kMaxFirstAgeMs) {
          if (v.generation != stale)
            NSLog(@"idroid-location: the host's fix is %lld s old: waiting for a newer one", (long long)(v.age_ms / 1000));
          stale = v.generation;
        } else if (have && v.generation != sent) {
          if (!sent) {
            enable_once();
            [simulation stopLocationSimulation];
            NSLog(@"idroid-location: the first fix (accuracy %.0f m): simulating it", v.fix.horizontal_accuracy);
          }
          [simulation clearSimulatedLocations];
          [simulation appendSimulatedLocation:location_of(&v)];
          [simulation flush];
          [simulation startLocationSimulation];
          sent = v.generation;
        } else if (!have && !sent && !said_waiting) {
          if (errno == ENOENT) NSLog(@"idroid-location: no fix from the host yet");
          else NSLog(@"idroid-location: cannot read the host's fix: %s", strerror(errno));
          said_waiting = YES;
        }
      }
      sleep(1);
    }
  }
}
