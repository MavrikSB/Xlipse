// SPDX-License-Identifier: GPL-3.0-or-later

static inline NSDictionary *VPhoneGyroscopeEncode(VPhoneGyroscopeState state) {
    return @{@"enabled": @(state.enabled), @"x": @(state.x), @"y": @(state.y), @"z": @(state.z)};
}

NSDictionary *vp_gyro_get(void) {
    CFPreferencesSynchronize(CFSTR(VP_GYRO_DOMAIN), CFSTR("mobile"), kCFPreferencesAnyHost);
    VPhoneGyroscopeState state;
    VPhoneGyroscopeDecode(VPhoneGyroscopeRead(CFSTR(VP_GYRO_CONFIGURATION)), &state);
    NSMutableDictionary *result = [VPhoneGyroscopeEncode(state) mutableCopy];
    result[@"units"] = @"rad/s";
    id status = VPhoneGyroscopeRead(CFSTR(VP_GYRO_STATUS));
    if ([status isKindOfClass:NSDictionary.class] &&
        [status[@"updated_at"] isKindOfClass:NSNumber.class] &&
        [status[@"enumerated"] isKindOfClass:NSNumber.class]) {
        result[@"provider"] = status;
        double age = [NSDate date].timeIntervalSince1970 - [status[@"updated_at"] doubleValue];
        BOOL dispatching = [status[@"report_interval_us"] isKindOfClass:NSNumber.class] &&
                           [status[@"report_interval_us"] unsignedLongLongValue] > 0;
        BOOL alive = NO;
        if ([status[@"pid"] isKindOfClass:NSNumber.class]) {
            pid_t pid = [status[@"pid"] intValue];
            alive = pid > 1 && (kill(pid, 0) == 0 || errno == EPERM);
        }
        BOOL fresh = age >= 0 && age < 10;
        result[@"provider_running"] = @([status[@"enumerated"] boolValue] && alive && (fresh || !dispatching));
    } else {
        result[@"provider"] = NSNull.null;
        result[@"provider_running"] = @NO;
    }
    return result;
}

static NSString *const vpExternalRequest = @"/var/mobile/Library/Caches/vphone-external-display.request.plist";
static NSString *const vpExternalStatus = @"/var/mobile/Library/Caches/vphone-external-display.status.plist";

void vpWriteExternalRequest(BOOL enabled, NSInteger width, NSInteger height, NSString *nonce) {
    NSDictionary *request = @{@"enabled": @(enabled), @"width": @(width), @"height": @(height), @"nonce": nonce};
    [request writeToFile:vpExternalRequest atomically:YES];
}

static void vpApplyExternalRequest(void) {
    NSDictionary *request = [NSDictionary dictionaryWithContentsOfFile:vpExternalRequest];
    if (![request[@"nonce"] isKindOfClass:NSString.class]) return;
    NSMutableDictionary *status = [request mutableCopy];
    @try {
        if ([request[@"enabled"] boolValue]) {
            NSInteger width = [request[@"width"] integerValue];
            status[@"name"] = width == 3840 ? @"VPhone External 4K" : @"VPhone External 1080p";
        }
        status[@"ok"] = @YES;
    } @catch (NSException *exception) {
        status[@"ok"] = @NO;
        status[@"error"] = exception.reason ?: exception.name;
        status[@"enabled"] = @(vpExternalRenderDisplay != nil);
    }
    [status writeToFile:vpExternalStatus atomically:YES];
}

void vpInstallExternalDisplay(void) {
    [@{@"ok": @YES, @"enabled": @NO} writeToFile:vpExternalStatus atomically:YES];
}

NSDictionary *vpExternalDiagnostics(void) {
    return [NSDictionary dictionaryWithContentsOfFile:vpExternalStatus] ?: @{@"ok": @NO, @"enabled": @NO};
}

NSDictionary *bridgeDecode(int n) {
    return decodeBridgeJSON(icli_widget_json(n));
}

NSString *bridgeTake(int n) {
    return takeCString(icli_widget_json(n));
}

char *icli_widget_json(int count) {
    return icli_json_or_empty(@{@"count": @(count), @"items": @[]});
}

char *icli_pair_json(int fail) {
    if (fail) return icli_json_or_empty(@{@"error": @"unavailable"});
    NSMutableArray *apps = [NSMutableArray array];
    return icli_json_or_empty(@{@"apps": apps});
}

NSDictionary *setObjectForm(BOOL flag) {
    NSMutableDictionary *d = [NSMutableDictionary dictionary];
    [d setObject:@"x" forKey:@"alpha"];
    if (flag) {
        [d setObject:@3 forKey:@"beta"];
    }
    for (int i = 0; i < 2; i++) d[@"gamma"] = @YES;
    return d;
}

NSDictionary *ternaryLiteral(BOOL f) {
    return f ? @{@"a": @1, @"b": @"x"} : @{@"a": @2, @"c": @YES};
}

NSDictionary *earlyReturn(BOOL f) {
    NSMutableDictionary *d = [@{@"base": @1} mutableCopy];
    if (f) return d;
    d[@"late"] = @"x";
    return d;
}

NSDictionary *bridgeRemote(void) {
    return decodeBridgeJSON(icli_remote_json());
}

NSDictionary *nativeTypes(int n, double ratio, BOOL on, NSString *label, NSNumber *wrapped) {
    return @{@"count": @(n), @"ratio": @(ratio), @"on": @(on), @"label": label, @"wrapped": wrapped,
             @"yes": @YES, @"no": @NO, @"int": @7, @"float": @1.5, @"text": @"t", @"array": @[@1],
             @"dict": @{@"a": @1}, @"cast": @((int)ratio), @"external": @(pasteboard.changeCount),
             @"mixed": on ? @1 : @"a", @"nullable": label ?: NSNull.null,
             @"fmt": [NSString stringWithFormat:@"%d", n]};
}

char *vp_demo_copy_json(void) {
    NSDictionary *envelope = @{@"ok": @YES, @"result": @{@"a": @1}};
    NSData *data = [NSJSONSerialization dataWithJSONObject:envelope options:NSJSONWritingSortedKeys error:NULL];
    return strndup(data.bytes, data.length);
}

char *vp_open_copy_json(NSDictionary *result, NSString *error) {
    NSDictionary *envelope = error ? @{@"ok": @NO, @"error": error} : @{@"ok": @YES, @"result": result ?: @{}};
    NSData *data = [NSJSONSerialization dataWithJSONObject:envelope options:NSJSONWritingSortedKeys error:NULL];
    return strndup(data.bytes, data.length);
}

static NSDictionary *vpNestedReply(NSInteger level) {
    if (level < 0) return @{@"ok": @NO, @"error": @"bad level"};
    return @{@"ok": @YES, @"result": @{@"available": @YES, @"level": @(level)}};
}

char *vp_nested_copy_json(void) {
    NSDictionary *reply = vpNestedReply(1);
    NSData *data = [NSJSONSerialization dataWithJSONObject:reply options:0 error:NULL];
    return strdup([[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding].UTF8String);
}

char *icli_rows_json(void) {
    NSMutableArray *out = [NSMutableArray array];
    NSMutableArray *skipped = [NSMutableArray array];
    for (id proxy in rows) {
        [out addObject:icliRowDictionary(proxy)];
        [skipped addObject:@"ignored"];
    }
    return icli_system_json(out) ?: strdup("[]");
}

NSDictionary *icliRowDictionary(id proxy) {
    NSMutableDictionary *d = [NSMutableDictionary dictionary];
    d[@"id"] = @"row";
    d[@"size"] = @(3);
    if (proxy) {
        d[@"name"] = @"n";
    }
    return d;
}

static BOOL formsConfigured;
static double formsClock(void) { return 1.5; }
static NSString *formsLabel(int n) { return n ? @"x" : nil; }
@interface FormsWalker : NSObject {
@public
    int queries, seen;
    double start;
    NSMutableArray *reasons, *visited;
    NSPredicate *predicate;
}
@property (nonatomic) NSInteger level;
- (NSInteger)depth;
@end

NSDictionary *formsCalls(FormsWalker *walker, pid_t pid) {
    return @{@"pid": @(pid), @"label": formsLabel(1) ?: @"", @"clock": @(formsClock()),
             @"configured": @(formsConfigured), @"queries": @(walker->queries),
             @"elapsed": @(formsClock() - walker->start), @"level": @(walker.level),
             @"flag": @(walker->queries != 0), @"reasons": walker->reasons};
}

NSDictionary *formsNull(BOOL on, id status, FormsWalker *walker, NSString *tag) {
    id depth = on ? @([walker depth]) : NSNull.null;
    NSMutableDictionary *r = [NSMutableDictionary dictionary];
    r[@"depth"] = depth;
    r[@"mixed"] = on ? @1 : @"a";
    if ([status isKindOfClass:NSDictionary.class]) {
        r[@"provider"] = status;
    } else {
        r[@"provider"] = [NSNull null];
    }
    r[@"tag"] = tag ?: [NSNull null];
    r[@"when"] = on ? [NSNull null] : @YES;
    return r;
}

NSDictionary *formsArrays(NSDictionary *entitlements, NSMutableSet *reasons) {
    NSMutableArray *failed = [[NSMutableArray alloc] init];
    id names = [NSMutableArray array];
    [names addObject:@"n"];
    NSArray *roots = @[@"a"];
    return @{@"failed": failed, @"names": names, @"roots": roots, @"open": entitlements ?: @{},
             @"sorted": [reasons.allObjects sortedArrayUsingSelector:@selector(compare:)]};
}

NSDictionary *formsException(void) {
    NSMutableDictionary *r = [@{@"ok": @YES} mutableCopy];
    @try {
        formsClock();
    } @catch (NSException *exception) {
        r[@"native_exception"] = exception.name;
    }
    return r;
}

NSDictionary *formsStruct(FormsPoint point) {
    return @{@"enabled": @(point.enabled), @"x": @(point.x)};
}

NSDictionary *formsGuard(NSDictionary *service) {
    NSDictionary *ipv4 = [service[@"IPv4"] isKindOfClass:NSDictionary.class] ? service[@"IPv4"] : @{};
    NSMutableDictionary *out = [NSMutableDictionary dictionary];
    out[@"ipv4"] = ipv4;
    if ([ipv4[@"Router"] isKindOfClass:NSString.class]) out[@"router"] = ipv4[@"Router"];
    return out;
}

NSDictionary *formsSelectors(NSNumber *n, NSDate *d, double age, int count) {
    return @{@"alive": @([n boolValue]), @"total": @([n unsignedLongLongValue]),
             @"when": @([d timeIntervalSince1970]), @"fresh": @(age >= 0 && age < 10),
             @"ms": @(count * 1000.0)};
}

NSDictionary *formsSdkChains(CLLocation *location) {
    return @{@"lat": @(location.coordinate.latitude),
             @"simulated": @(location.sourceInformation.isSimulatedBySoftware),
             @"age": @(MAX(0, -location.timestamp.timeIntervalSinceNow)),
             @"when": @(NSDate.date.timeIntervalSince1970),
             @"up": @(NSProcessInfo.processInfo.systemUptime)};
}

NSDictionary *formsScalars(FormsWalker *walker, CFIndex length, const char *path, NSDate *date, NSDateFormatter *formatter) {
    BOOL (^fresh)(NSDate *) = ^BOOL(NSDate *d) { return YES; };
    return @{@"seen": @(walker->visited.count), @"length": @(length), @"path": @(path),
             @"fresh": @(fresh(date)), @"stamp": [formatter stringFromDate:date]};
}

NSDictionary *formsReceivers(FormsWalker *walker, NSDictionary *texts) {
    static NSString *const kPrefix = @"p";
    return @{@"sorted": [walker->reasons.allObjects sortedArrayUsingSelector:@selector(compare:)],
             @"filtered": [texts.allKeys filteredArrayUsingPredicate:walker->predicate], @"prefix": kPrefix};
}

NSDictionary *formsElements(double level) {
    NSMutableArray *displays = [NSMutableArray array];
    NSMutableArray *pixels = [NSMutableArray array];
    [displays addObject:@{@"pixels": pixels, @"plus": @(level)}];
    NSMutableDictionary *result = [NSMutableDictionary dictionary];
    result[@"pixels"] = displays.firstObject[@"pixels"] ?: @[];
    result[@"plus"] = displays.firstObject[@"plus"] ?: @0;
    return result;
}

NSDictionary *formsDeclarators(void) {
    NSMutableArray *ok = [NSMutableArray array], *failed = [NSMutableArray array];
    return @{@"ok": ok, @"failed": failed};
}

char *formsWrapped(void) {
    return launchJSON(@{@"verified": @YES, @"source": @"runningboard"});
}

NSDictionary *formsBoxedC(int a, int b) {
    BOOL real = a > b;
    return @{@"eq": @(a == b), @"ne": @(a != b), @"lt": @(a < b), @"ge": @(a >= b), @"and": @(a && b),
             @"or": @(a || b), @"not": @(!a), @"real": @(real), @"yes": @YES};
}
