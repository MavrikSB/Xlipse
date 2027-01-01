// SPDX-License-Identifier: GPL-3.0-or-later

#import <CoreLocation/CoreLocation.h>
#import <ExternalAccessory/ExternalAccessory.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <notify.h>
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
+ (id)activeLocationClientsWithInfo;
+ (id)appsUsingLocationWithInfo;
+ (BOOL)isLocationActiveForLocationDictionary:(NSDictionary*)dict;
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
static BOOL need_fresh_fix;
static NSTimer* resume_timer;
static NSTimer* idle_timer;
static int published_demand = -1;
static int status_token = -1;
static int statusbar_token = -1;
static dispatch_queue_t demand_queue;
static struct HostDemandGate demand_gate;

static void publish_demand(uint32_t demand) {
  if (published_demand == (int)demand) return;
  published_demand = (int)demand;
  sysctlbyname("net.idroid.location.demand", NULL, NULL, &demand, sizeof demand);
  NSLog(@"idroid-location: demand -> %u", demand);
}

static const uint32_t kDemandOff = 0;
static const uint32_t kDemandBalanced = 1;
static const uint32_t kDemandHigh = 2;

static uint32_t client_dict_demand_level(NSDictionary* dict, BOOL checkDict) {
  if ([dict[@"isSystemService"] boolValue]) return kDemandOff;
  if (checkDict && ![CLLocationManager isLocationActiveForLocationDictionary:dict]) return kDemandOff;
  double started = [dict[@"LocationTimeStarted"] doubleValue];
  double stopped = [dict[@"LocationTimeStopped"] doubleValue];
  if (!(started > 0 && started > stopped)) return kDemandOff;
  id acc = dict[@"LocationDesiredAccuracy"];
  if ([acc isKindOfClass:[NSNumber class]]) {
    double meters = [(NSNumber*)acc doubleValue];
    if (meters >= 100.0) return kDemandBalanced;
  }
  return kDemandHigh;
}

static uint32_t clients_demand_level(id clients, BOOL checkDict) {
  if (!clients) return kDemandOff;
  NSArray* entries = nil;
  if ([clients isKindOfClass:[NSDictionary class]]) {
    entries = [(NSDictionary*)clients allValues];
  } else if ([clients isKindOfClass:[NSArray class]]) {
    entries = (NSArray*)clients;
  } else {
    return kDemandOff;
  }
  uint32_t best = kDemandOff;
  for (id item in entries) {
    if (![item isKindOfClass:[NSDictionary class]]) continue;
    uint32_t lvl = client_dict_demand_level((NSDictionary*)item, checkDict);
    if (lvl > best) best = lvl;
    if (best == kDemandHigh) break;
  }
  return best;
}

static BOOL needs_bootstrap(void) {
  return access(kEnabledMark, F_OK) != 0;
}

static uint32_t query_location_demand_level(void) {
  if (needs_bootstrap()) return kDemandBalanced;
  uint32_t best = kDemandOff;
  BOOL checkDict = [CLLocationManager respondsToSelector:@selector(isLocationActiveForLocationDictionary:)];
  if ([CLLocationManager respondsToSelector:@selector(activeLocationClientsWithInfo)]) {
    uint32_t lvl = clients_demand_level([CLLocationManager activeLocationClientsWithInfo], checkDict);
    if (lvl > best) best = lvl;
  }
  if (best < kDemandHigh && [CLLocationManager respondsToSelector:@selector(appsUsingLocationWithInfo)]) {
    uint32_t lvl = clients_demand_level([CLLocationManager appsUsingLocationWithInfo], checkDict);
    if (lvl > best) best = lvl;
  }
  if (best == kDemandOff && statusbar_token >= 0) {
    uint64_t sb = 0;
    if (notify_get_state(statusbar_token, &sb) == NOTIFY_STATUS_OK && sb != 0)
      best = kDemandBalanced;
  }
  return best;
}

static void apply_demand_on_main(uint32_t level) {
  if (needs_bootstrap()) {
    if (level < kDemandBalanced) level = kDemandBalanced;
  } else if (receiver) {
    level = kDemandOff;
  }
  if (published_demand < 0 || (int)level >= published_demand) {
    [idle_timer invalidate];
    idle_timer = nil;
    publish_demand(level);
  } else if (!idle_timer) {
    idle_timer = [NSTimer scheduledTimerWithTimeInterval:2.0 repeats:NO block:^(NSTimer* timer) {
      if (timer != idle_timer) return;
      idle_timer = nil;
      uint64_t gen = host_demand_current(&demand_gate);
      dispatch_async(demand_queue, ^{
        uint32_t still = query_location_demand_level();
        dispatch_async(dispatch_get_main_queue(), ^{
          if (!host_demand_is_current(&demand_gate, gen)) return;
          uint32_t want = needs_bootstrap()
                              ? (still > kDemandBalanced ? still : kDemandBalanced)
                              : (receiver ? kDemandOff : still);
          publish_demand(want);
        });
      });
    }];
  }
}

static void schedule_demand_check(void) {
  uint64_t gen = host_demand_next(&demand_gate);
  dispatch_async(demand_queue, ^{
    uint32_t level = query_location_demand_level();
    dispatch_async(dispatch_get_main_queue(), ^{
      if (!host_demand_is_current(&demand_gate, gen)) return;
      apply_demand_on_main(level);
    });
  });
}

static void send_fix(const struct Value* v, BOOL resuming) {
  BOOL first = !host.sent;
  struct HostFixAction action = host_fix(&host, v->generation, v->age_ms, receiver || resume_timer, resuming);
  if (action.initialize) {
    enable_once();
    schedule_demand_check();
  }
  if (!action.simulate || (need_fresh_fix && v->age_ms > kMaxFirstAgeMs)) {
    if (first && v->generation && v->age_ms > kMaxFirstAgeMs)
      NSLog(@"idroid-location: the host's fix is %lld s old: waiting for a newer one", (long long)(v->age_ms / 1000));
    return;
  }
  need_fresh_fix = NO;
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
    need_fresh_fix = YES;
    [resume_timer invalidate];
    resume_timer = nil;
    if (simulating) {
      [simulation stopLocationSimulation];
      [simulation clearSimulatedLocations];
    }
    NSLog(@"idroid-location: GPS accessory connected");
    schedule_demand_check();
  } else {
    schedule_demand_check();
    resume_timer = [NSTimer scheduledTimerWithTimeInterval:2 repeats:NO block:^(NSTimer* timer) {
      if (timer != resume_timer) return;
      resume_timer = nil;
      struct Value v;
      if (read_fix(&v) && v.age_ms <= kMaxFirstAgeMs) send_fix(&v, YES);
      schedule_demand_check();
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

#ifdef IDROID_LOCATION_EMBEDDED
void idroid_location_bridge_start(void) {
  dispatch_async(dispatch_get_main_queue(), ^{
    @autoreleasepool {
      if (!dlopen("/System/Library/Frameworks/CoreLocation.framework/CoreLocation", RTLD_NOW)) {
        NSLog(@"idroid-location: no CoreLocation");
        return;
      }
      Class manager_class = NSClassFromString(@"CLSimulationManager");
      if (!manager_class || ![manager_class instancesRespondToSelector:@selector(appendSimulatedLocation:)]) {
        NSLog(@"idroid-location: this CoreLocation has no CLSimulationManager");
        return;
      }
      simulation = [manager_class new];
      demand_queue = dispatch_queue_create("dev.idroid.location.demand", DISPATCH_QUEUE_SERIAL);
      notify_register_dispatch("com.apple.locationd.status", &status_token,
                               dispatch_get_main_queue(), ^(__unused int token) {
        schedule_demand_check();
      });
      notify_register_dispatch("com.apple.locationd.statusbar", &statusbar_token,
                               dispatch_get_main_queue(), ^(__unused int token) {
        schedule_demand_check();
      });
      EAAccessoryManager* manager = EAAccessoryManager.sharedAccessoryManager;
      for (NSString* name in @[EAAccessoryDidConnectNotification, EAAccessoryDidDisconnectNotification]) {
        [NSNotificationCenter.defaultCenter addObserverForName:name object:nil queue:NSOperationQueue.mainQueue
                                                   usingBlock:^(__unused NSNotification* note) {
          update_receivers(manager.connectedAccessories);
        }];
      }
      [manager registerForLocalNotifications];
      update_receivers(manager.connectedAccessories);
      schedule_demand_check();
      dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ watch_fixes(); });
    }
  });
}
#else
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
    demand_queue = dispatch_queue_create("dev.idroid.location.demand", DISPATCH_QUEUE_SERIAL);
    notify_register_dispatch("com.apple.locationd.status", &status_token,
                             dispatch_get_main_queue(), ^(__unused int token) {
      schedule_demand_check();
    });
    notify_register_dispatch("com.apple.locationd.statusbar", &statusbar_token,
                             dispatch_get_main_queue(), ^(__unused int token) {
      schedule_demand_check();
    });
    EAAccessoryManager* manager = EAAccessoryManager.sharedAccessoryManager;
    for (NSString* name in @[EAAccessoryDidConnectNotification, EAAccessoryDidDisconnectNotification]) {
      [NSNotificationCenter.defaultCenter addObserverForName:name object:nil queue:NSOperationQueue.mainQueue
                                                 usingBlock:^(__unused NSNotification* note) {
        update_receivers(manager.connectedAccessories);
      }];
    }
    [manager registerForLocalNotifications];
    update_receivers(manager.connectedAccessories);
    schedule_demand_check();
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ watch_fixes(); });
    [NSRunLoop.mainRunLoop run];
    return 1;
  }
}
#endif
