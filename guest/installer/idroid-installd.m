// SPDX-License-Identifier: GPL-3.0-or-later

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#include <crt_externs.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <notify.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "adhoc_sign.h"
#include "clipboard_restore.h"
#include "install_choice.h"
#import "install_transaction.h"
#import "install_registration.h"
#import "jb_sync.h"
#import "network_check.h"
#include "pkg_spawn.h"

@interface LSApplicationWorkspace : NSObject
+ (instancetype)defaultWorkspace;
- (BOOL)openApplicationWithBundleID:(NSString *)identifier;
- (BOOL)_LSPrivateRebuildApplicationDatabasesForSystemApps:(BOOL)system internal:(BOOL)internal user:(BOOL)user;
- (BOOL)applicationIsInstalled:(NSString*)bundleID;
@end

@interface IDroidAXServer : NSObject
+ (instancetype)server;
- (BOOL)showControlCenter:(BOOL)show;
- (BOOL)showNotificationCenter:(BOOL)show;
- (BOOL)isOrientationLocked;
- (void)setOrientationLocked:(BOOL)locked;
@end

@interface MCMContainer : NSObject
+ (instancetype)containerWithIdentifier:(NSString*)ident createIfNecessary:(BOOL)create existed:(BOOL*)existed error:(NSError**)error;
@property(readonly) NSURL* url;
@end

extern SInt32 displayNotice(CFTimeInterval timeout, CFOptionFlags flags, CFURLRef iconURL,
                            CFURLRef soundURL, CFURLRef localizationURL, CFStringRef alertHeader,
                            CFStringRef alertMessage, CFStringRef defaultButtonTitle)
    __asm__("_CFUserNotificationDisplayNotice");

static NSString* const kTransactions = @"/private/var/mobile/Library/iDroidInstallTransactions";
static NSString* const kInbox = @"/private/var/mobile/Media/iDroidInbox";
static NSString* const kJBApps = @"/private/var/jb/Applications";
static NSString* const kJBRegisteredApps = @"/private/var/idroid/jb-apps.plist";
static const char kHomeReady[] = "/private/var/idroid/home-ready";
static pthread_mutex_t g_install_lock = PTHREAD_MUTEX_INITIALIZER;

static IDroidAXServer* axSpringBoardServer(void) {
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    dlopen("/System/Library/PrivateFrameworks/AccessibilityUtilities.framework/AccessibilityUtilities", RTLD_LAZY);
  });
  Class cls = NSClassFromString(@"AXSpringBoardServer");
  return [cls respondsToSelector:@selector(server)] ? [cls server] : nil;
}

static dispatch_queue_t orientationLockQueue(void) {
  static dispatch_queue_t q;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    q = dispatch_queue_create("dev.idroid.orientation-lock", DISPATCH_QUEUE_SERIAL);
  });
  return q;
}

static BOOL gSpringBoardReady = NO;
static int gLastOrientationLock = -1;
static BOOL gBootOrientationPending;

#ifdef IDROID_HOST_BRIDGE_EMBEDDED
static const char kSelf[] = "/usr/libexec/idroid-daemon";
#else
static const char kSelf[] = "/usr/libexec/idroid-installd";
#endif
static const char kOrientationHelper[] = "--orientation-lock";

static int orientationLockHelper(const char *what) {
  IDroidAXServer *server = axSpringBoardServer();
  if (![server respondsToSelector:@selector(isOrientationLocked)]) return 2;
  if (strcmp(what, "query") != 0) {
    BOOL want = strcmp(what, "lock") == 0;
    if (![server respondsToSelector:@selector(setOrientationLocked:)]) return 2;
    if ([server isOrientationLocked] != want) {
      [server setOrientationLocked:want];
      for (int i = 0; i < 20 && [server isOrientationLocked] != want; ++i) usleep(50000);
    }
  }
  return [server isOrientationLocked] ? 1 : 0;
}

static int runOrientationHelper(const char *what) {
  char *argv[] = {(char *)kSelf, (char *)kOrientationHelper, (char *)what, NULL};
  pid_t pid;
  int err = pkgSpawn(&pid, kSelf, NULL, 0, argv, *_NSGetEnviron());
  if (err != 0) {
    NSLog(@"orientation-lock helper: %s", strerror(err));
    return -1;
  }
  int status = 0;
  for (int waited = 0;; waited += 20) {
    pid_t r = waitpid(pid, &status, WNOHANG);
    if (r == pid) break;
    if (r < 0 && errno != EINTR) return -1;
    if (waited >= 5000) {
      kill(pid, SIGKILL);
      while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
      NSLog(@"orientation-lock helper: no answer");
      return -1;
    }
    usleep(20000);
  }
  return WIFEXITED(status) && WEXITSTATUS(status) <= 1 ? WEXITSTATUS(status) : -1;
}

static void reportOrientationLock(BOOL locked) {
  int fd = open("/dev/idroid-orientation-lock", O_WRONLY | O_CLOEXEC);
  if (fd < 0) {
    NSLog(@"orientation-lock: %s", strerror(errno));
    return;
  }
  const char *val = locked ? "1\n" : "0\n";
  ssize_t n = write(fd, val, 2);
  int err = errno;
  close(fd);
  if (n != 2) {
    NSLog(@"orientation-lock write: %s", strerror(err));
    return;
  }
  gLastOrientationLock = locked ? 1 : 0;
}

static void publishOrientationLock(BOOL force) {
  if (!gSpringBoardReady) return;
  int locked = runOrientationHelper("query");
  if (locked >= 0 && (force || gLastOrientationLock != locked)) reportOrientationLock(locked == 1);
}

static void watchOrientationLock(void) {
  dispatch_queue_t q = orientationLockQueue();
  dispatch_async(q, ^{
    if (access(kHomeReady, F_OK) == 0) {
      gSpringBoardReady = YES;
      publishOrientationLock(YES);
    }
  });
  static int token;
  notify_register_dispatch("com.apple.backboardd.orientationlock", &token, q, ^(int t) {
    (void)t;
    publishOrientationLock(NO);
  });
}

static void watchHome(void) {
  static int token;
  notify_register_dispatch("com.apple.springboard.finishedstartup", &token,
                           dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(int t) {
    (void)t;
    mkdir("/private/var/idroid", 0755);
    char part[sizeof kHomeReady + 5];
    snprintf(part, sizeof part, "%s.part", kHomeReady);
    int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    bool written = fd >= 0 && write(fd, "1\n", 2) == 2;
    if (fd >= 0 && close(fd) != 0) written = false;
    if (!written || rename(part, kHomeReady) != 0)
      NSLog(@"%s: %s", kHomeReady, strerror(errno));
    else {
      NSLog(@"the Home Screen is up");
      dispatch_async(orientationLockQueue(), ^{
        gSpringBoardReady = YES;
        publishOrientationLock(YES);
      });
    }
  });
}

static void alert(NSString* title, NSString* message) {
  NSLog(@"%@: %@", title, message);
  displayNotice(0, 0 , NULL, NULL, NULL, (__bridge CFStringRef)title,
                (__bridge CFStringRef)message, CFSTR("OK"));
}

static NSString* executableProblem(NSString* path) {
  NSData* d = [NSData dataWithContentsOfFile:path options:NSDataReadingMappedIfSafe error:nil];
  if (d.length < sizeof(struct mach_header_64)) return @"Its executable is missing.";
  const uint8_t* base = (const uint8_t*)d.bytes;
  NSMutableArray<NSNumber*>* slices = [NSMutableArray array];
  uint32_t magic = *(const uint32_t*)base;
  if (magic == FAT_CIGAM) {
    uint32_t n = OSSwapBigToHostInt32(((const struct fat_header*)base)->nfat_arch);
    const struct fat_arch* a = (const struct fat_arch*)(base + sizeof(struct fat_header));
    for (uint32_t i = 0; i < n && (const uint8_t*)(a + i + 1) <= base + d.length; ++i)
      if ((cpu_type_t)OSSwapBigToHostInt32(a[i].cputype) == CPU_TYPE_ARM64) [slices addObject:@(OSSwapBigToHostInt32(a[i].offset))];
  } else if (magic == MH_MAGIC_64 && ((const struct mach_header_64*)base)->cputype == CPU_TYPE_ARM64) {
    [slices addObject:@0];
  }
  if (!slices.count) return @"It has no 64-bit ARM code.";
  for (NSNumber* o in slices) {
    uint64_t at = o.unsignedLongLongValue;
    if (at + sizeof(struct mach_header_64) > d.length) return @"Its executable is cut short.";
    const struct mach_header_64* mh = (const struct mach_header_64*)(base + at);
    uint64_t end = at + sizeof *mh + mh->sizeofcmds;
    if (end > d.length) return @"Its executable is cut short.";
    at += sizeof *mh;
    for (uint32_t i = 0; i < mh->ncmds && at + sizeof(struct encryption_info_command_64) <= end; ++i) {
      const struct load_command* lc = (const struct load_command*)(base + at);
      if (lc->cmdsize < sizeof *lc) break;
      if (lc->cmd == LC_ENCRYPTION_INFO_64 && ((const struct encryption_info_command_64*)lc)->cryptid)
        return @"It is encrypted by the App Store. Only decrypted IPA files can be installed.";
      at += lc->cmdsize;
    }
  }
  return nil;
}

static NSURL* container(NSString* cls, NSString* bundleID, NSError** err) {
  BOOL existed = NO;
  return [[NSClassFromString(cls) containerWithIdentifier:bundleID createIfNecessary:YES existed:&existed error:err] url];
}

static BOOL registerAppGroup(NSString* ident, uint64_t dataClass, NSString* parentID, NSString* groupID) {
  static uint64_t (*setCS)(const char*, void*, void*);
  static void* (*cfToXpc)(CFTypeRef);
  static void (*xpcRel)(void*);
  if (!setCS) {
    setCS = dlsym(RTLD_DEFAULT, "container_set_code_signing_info_for_identifier");
    cfToXpc = dlsym(RTLD_DEFAULT, "_CFXPCCreateXPCObjectFromCFObject");
    xpcRel = dlsym(RTLD_DEFAULT, "xpc_release");
  }
  if (!setCS || !cfToXpc || !xpcRel) return NO;
  NSDictionary* csInfo = @{
    @"com.apple.MobileContainerManager.Entitlements": @{
      @"com.apple.security.application-groups": @[groupID],
    },
  };
  NSMutableDictionary* opts = [NSMutableDictionary dictionaryWithObject:@(dataClass)
                                                                 forKey:@"com.apple.MobileContainerManager.DataContainerClass"];
  if (parentID) opts[@"com.apple.MobileContainerManager.ParentBundleID"] = parentID;
  void* xInfo = cfToXpc((__bridge CFTypeRef)csInfo);
  void* xOpts = cfToXpc((__bridge CFTypeRef)opts);
  if (!xInfo || !xOpts) {
    if (xInfo) xpcRel(xInfo);
    if (xOpts) xpcRel(xOpts);
    return NO;
  }
  uint64_t status = setCS(ident.UTF8String, xInfo, xOpts);
  xpcRel(xInfo);
  xpcRel(xOpts);
  if (status != 1) NSLog(@"container_set_code_signing_info_for_identifier(%@) failed: %llu", ident, status);
  return status == 1;
}

static BOOL trackedInstall(NSString* entry) {
  NSString* job = [@"/private/var/idroid/install-jobs" stringByAppendingPathComponent:entry.lastPathComponent];
  return regularMarker(job);
}

static BOOL installReceipt(NSString* entry, NSString* stage, NSString* detail) {
  NSString* dir = [kInbox stringByAppendingPathComponent:@".results"];
  if (mkdir(dir.fileSystemRepresentation, 0700) && errno != EEXIST) return NO;
  if (!realDirectory(dir)) return NO;
  NSString* file = [dir stringByAppendingPathComponent:entry.lastPathComponent];
  NSString* text = [NSString stringWithFormat:@"%@\n%@", stage, detail ?: @""];
  return [text writeToFile:file atomically:YES encoding:NSUTF8StringEncoding error:nil];
}

static BOOL completedInstall(NSString* entry) {
  NSString* dir = [kInbox stringByAppendingPathComponent:@".results"];
  NSString* file = [dir stringByAppendingPathComponent:entry.lastPathComponent];
  if (!realDirectory(dir) || !regularMarker(file)) return NO;
  int fd = open(file.fileSystemRepresentation, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) return NO;
  char buf[32] = {0};
  ssize_t n = read(fd, buf, sizeof buf - 1);
  close(fd);
  if (n <= 0) return NO;
  return !strncmp(buf, "installed\n", 10) || !strncmp(buf, "invalid\n", 8) ||
         !strncmp(buf, "failed\n", 7) || !strncmp(buf, "restored\n", 9);
}

static const char kSideloadTeam[] = "IDROIDAPPS";

static NSDictionary* bundleInfo(NSString* dir, NSMutableDictionary<NSString*, id>* cache) {
  id cached = cache[dir];
  if (cached) return [cached isKindOfClass:NSDictionary.class] ? (NSDictionary*)cached : nil;
  NSData* data = [NSData dataWithContentsOfFile:[dir stringByAppendingPathComponent:@"Info.plist"]];
  NSDictionary* info = data ? [NSPropertyListSerialization propertyListWithData:data
                                                                        options:NSPropertyListImmutable
                                                                         format:NULL
                                                                          error:nil] : nil;
  id bid = [info isKindOfClass:NSDictionary.class] ? info[@"CFBundleIdentifier"] : nil;
  BOOL ok = [bid isKindOfClass:NSString.class] && ((NSString*)bid).length > 0;
  cache[dir] = ok ? info : NSNull.null;
  return ok ? info : nil;
}

static NSString* frameworkNeedleForRel(NSString* relUnderFrameworks) {
  NSRange slash = [relUnderFrameworks rangeOfString:@"/"];
  if (slash.location != NSNotFound) {
    NSString* top = [relUnderFrameworks substringToIndex:slash.location];
    if ([top hasSuffix:@".framework"]) return [NSString stringWithFormat:@"/%@/", top];
  }
  NSString* base = relUnderFrameworks.lastPathComponent;
  if (base.length) return [NSString stringWithFormat:@"/%@", base];
  return nil;
}

static void ensureSharedFwScan(NSString* appDir, NSArray<NSString*>* appEntries,
                               AdhocFrameworkScan* sharedScan, BOOL* sharedScanned) {
  if (!sharedScan || !sharedScanned || *sharedScanned) return;
  *sharedScanned = YES;
  if (!appDir || !appEntries.count) return;
  for (NSString* rel in appEntries) {
    if (![rel hasPrefix:@"Frameworks/"]) continue;
    NSString* sub = [rel substringFromIndex:11 ];
    NSString* needle = frameworkNeedleForRel(sub);
    if (!needle) continue;
    NSString* full = [appDir stringByAppendingPathComponent:rel];
    adhoc_fw_scan_add(sharedScan, full.fileSystemRepresentation, needle.UTF8String);
  }
}

static BOOL binaryNeedsCloudKit(NSString* exePath, NSString* bundleDir, BOOL isAppex,
                                NSString* appDir, NSArray<NSString*>* appEntries,
                                AdhocFrameworkScan* sharedScan, BOOL* sharedScanned) {
  if (adhoc_macho_links_dylib(exePath.fileSystemRepresentation, "/CloudKit.framework/")) return YES;
  if (!appDir || !appEntries.count) return NO;
  ensureSharedFwScan(appDir, appEntries, sharedScan, sharedScanned);
  if (!isAppex) {
    if (!sharedScan) return NO;
    for (size_t i = 0; i < sharedScan->count; ++i) {
      if (sharedScan->items[i].links_cloudkit) return YES;
    }
    return NO;
  }
  NSString* appSlash = [appDir hasSuffix:@"/"] ? appDir : [appDir stringByAppendingString:@"/"];
  NSString* localFwPrefix = nil;
  if ([bundleDir hasPrefix:appSlash]) {
    localFwPrefix =
        [[[bundleDir substringFromIndex:appSlash.length] stringByAppendingString:@"/"]
            stringByAppendingString:@"Frameworks/"];
  }
  NSMutableArray<NSString*>* paths = [NSMutableArray array];
  NSMutableArray<NSString*>* needles = [NSMutableArray array];
  if (localFwPrefix) {
    for (NSString* rel in appEntries) {
      if (![rel hasPrefix:localFwPrefix]) continue;
      NSString* sub = [rel substringFromIndex:localFwPrefix.length];
      NSString* needle = frameworkNeedleForRel(sub);
      if (!needle) continue;
      [paths addObject:[appDir stringByAppendingPathComponent:rel]];
      [needles addObject:needle];
    }
  }
  NSUInteger count = paths.count;
  const char** cPaths = count ? calloc(count, sizeof(const char*)) : NULL;
  const char** cNeedles = count ? calloc(count, sizeof(const char*)) : NULL;
  if (count && (!cPaths || !cNeedles)) {
    free(cPaths);
    free(cNeedles);
    return NO;
  }
  for (NSUInteger i = 0; i < count; ++i) {
    cPaths[i] = paths[i].fileSystemRepresentation;
    cNeedles[i] = needles[i].UTF8String;
  }
  BOOL needed = adhoc_binary_needs_cloudkit_cached(exePath.fileSystemRepresentation, sharedScan,
                                                   cPaths, cNeedles, count);
  free(cPaths);
  free(cNeedles);
  return needed;
}

static enum AdhocSignResult signBinary(NSString* path, NSMutableDictionary<NSString*, id>* cache,
                                       BOOL allowResign, NSString* appDir,
                                       NSArray<NSString*>* appEntries,
                                       AdhocFrameworkScan* sharedScan, BOOL* sharedScanned) {
  NSString* dir = path.stringByDeletingLastPathComponent;
  NSDictionary* info = bundleInfo(dir, cache);
  NSString* ident = info ? info[@"CFBundleIdentifier"] : path.lastPathComponent;
  id exe = info[@"CFBundleExecutable"];
  BOOL isApp = [dir.pathExtension isEqualToString:@"app"];
  BOOL isAppex = [dir.pathExtension isEqualToString:@"appex"];
  BOOL main = [exe isKindOfClass:NSString.class] && [exe isEqualToString:path.lastPathComponent] &&
               ([dir.pathExtension isEqualToString:@"app"] || [dir.pathExtension isEqualToString:@"appex"]);
  BOOL cloudkit = main && allowResign &&
                   binaryNeedsCloudKit(path, dir, isAppex, appDir, appEntries,
                                       sharedScan, sharedScanned);
  const BOOL replace = main && allowResign && adhoc_file_has_arm64(path.fileSystemRepresentation);
  NSString *installedExePath = nil;
  if (replace) {
    LSApplicationProxy *installed =
        [NSClassFromString(@"LSApplicationProxy") applicationProxyForIdentifier:ident];
    NSString *bundle = installed.bundleURL.path;
    if (!bundle.length) {
      NSDictionary *containerInfo = appDir.length ? bundleInfo(appDir, cache) : nil;
      NSString *containerId = containerInfo[@"CFBundleIdentifier"];
      if ([containerId isKindOfClass:NSString.class] && containerId.length) {
        LSApplicationProxy *container =
            [NSClassFromString(@"LSApplicationProxy") applicationProxyForIdentifier:containerId];
        NSString *containerPath = container.bundleURL.path;
        NSString *plugins = [containerPath stringByAppendingPathComponent:@"PlugIns"];
        NSFileManager *files = NSFileManager.defaultManager;
        for (NSString *entry in [files contentsOfDirectoryAtPath:plugins error:NULL]) {
          NSString *candidate = [plugins stringByAppendingPathComponent:entry];
          NSDictionary *candidateInfo = bundleInfo(candidate, cache);
          if ([candidateInfo[@"CFBundleIdentifier"] isEqual:ident]) { bundle = candidate; break; }
        }
      }
    }
    NSDictionary *ownerInfo = (isAppex && appDir.length) ? bundleInfo(appDir, cache) : nil;
    id ownerName = ownerInfo[@"CFBundleIdentifier"];
    NSString *ownerId = [ownerName isKindOfClass:NSString.class] ? ownerName : nil;
    if (idroid_installed_look_in_owner(isAppex ? 1 : 0, bundle.length ? 1 : 0,
                                       ownerId.length ? 1 : 0)) {
      BOOL ownerExisted = NO;
      NSURL *ownerURL = [[NSClassFromString(@"MCMAppContainer") containerWithIdentifier:ownerId
                                                                      createIfNecessary:NO
                                                                                 existed:&ownerExisted
                                                                                   error:nil] url];
      if (ownerExisted && ownerURL.path.length) {
        NSFileManager *files = NSFileManager.defaultManager;
        for (NSString *file in [files contentsOfDirectoryAtPath:ownerURL.path error:NULL]) {
          if (![file.pathExtension isEqualToString:@"app"]) continue;
          NSString *plugins = [[ownerURL.path stringByAppendingPathComponent:file]
              stringByAppendingPathComponent:@"PlugIns"];
          for (NSString *ext in [files contentsOfDirectoryAtPath:plugins error:NULL]) {
            if (![ext.pathExtension isEqualToString:@"appex"]) continue;
            NSString *candidate = [plugins stringByAppendingPathComponent:ext];
            NSDictionary *candidateInfo = bundleInfo(candidate, cache);
            if ([candidateInfo[@"CFBundleIdentifier"] isEqual:ident]) { bundle = candidate; break; }
          }
          if (bundle.length) break;
        }
      }
    }
    if (!bundle.length && isApp) {
      BOOL existed = NO;
      NSURL *containerURL = [[NSClassFromString(@"MCMAppContainer") containerWithIdentifier:ident
                                                                          createIfNecessary:NO
                                                                                     existed:&existed
                                                                                       error:nil] url];
      struct idroid_installed_facts facts = {0, 0, 0, 0};
      if (existed && containerURL.path.length) {
        facts.container_existed = 1;
        NSFileManager *files = NSFileManager.defaultManager;
        NSArray* contents = [files contentsOfDirectoryAtPath:containerURL.path error:NULL];
        facts.container_listed = contents != nil ? 1 : 0;
        for (NSString *file in contents) {
          if (![file.pathExtension isEqualToString:@"app"]) continue;
          ++facts.bundles;
          NSString *candidate = [containerURL.path stringByAppendingPathComponent:file];
          NSDictionary *candidateInfo = bundleInfo(candidate, cache);
          if ([candidateInfo[@"CFBundleIdentifier"] isEqual:ident]) {
            if (++facts.matching == 1) bundle = candidate;
          }
        }
      }
      if (idroid_installed_choose(&facts) == IDROID_INSTALLED_REFUSE) return ADHOC_SIGN_ERROR;
    }
    NSDictionary *installedInfo = bundle.length ? bundleInfo(bundle, cache) : nil;
    id installedExe = installedInfo[@"CFBundleExecutable"];
    if ([installedExe isKindOfClass:NSString.class] && [installedExe length])
      installedExePath = [bundle stringByAppendingPathComponent:installedExe];
  }
  struct AdhocSignInfo sign = {ident.UTF8String, kSideloadTeam, NULL, 0, NULL, 0, !allowResign,
                                replace};
  uint8_t *xml = NULL, *der = NULL;
  if (main && !adhoc_update_entitlements(kSideloadTeam, ident.UTF8String,
                                         installedExePath.length ? installedExePath.fileSystemRepresentation : NULL,
                                         NULL, cloudkit, &xml, &sign.ents_xml_len, &der,
                                         &sign.ents_der_len))
    return ADHOC_SIGN_ERROR;
  sign.ents_xml = xml;
  sign.ents_der = der;
  enum AdhocSignResult result = adhoc_sign_file_info(path.fileSystemRepresentation, &sign);
  free(xml);
  free(der);
  if (sign.replace_entitlements && result == ADHOC_SIGN_SKIPPED) result = ADHOC_SIGN_ERROR;
  if (main && result == ADHOC_SIGN_SIGNED)
    NSLog(@"%@: signed with the keychain access group %s.%@%@", path.lastPathComponent, kSideloadTeam, ident,
          cloudkit ? @" and CloudKit entitlements" : @"");
  return result;
}

static RegisterBundle const rebuildRegistration = ^BOOL(NSString* ident, NSString* path, BOOL required, NSDictionary* info) {
  LSApplicationWorkspace* ws = [NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace];
  NSDate* t0 = [NSDate date];
  BOOL rebuilt = [ws _LSPrivateRebuildApplicationDatabasesForSystemApps:YES internal:NO user:NO];
  BOOL present = [ws applicationIsInstalled:ident];
  NSLog(@"%@ LaunchServices rebuilt=%d present=%d in %.1f s", ident, rebuilt, present, -t0.timeIntervalSinceNow);
  return rebuilt && (present ? path && registeredAt(ident, path, info) : !required);
};

static NSString *clipboardContainer(LSApplicationWorkspace *ws, NSString *ident) {
  if (![ws applicationIsInstalled:ident]) return nil;
  LSApplicationProxy *proxy = [NSClassFromString(@"LSApplicationProxy") applicationProxyForIdentifier:ident];
  NSString *path = proxy.bundleURL.path;
  if (!path.length) return nil;
  NSDictionary *info = installDictionary([path stringByAppendingPathComponent:@"Info.plist"]);
  if (!registeredAt(ident, path, info)) return nil;
  if ([ident isEqual:@"dev.idroid.install"] && [info[@"CFBundleVersion"] integerValue] < 3) return nil;
  BOOL existed = NO;
  NSURL *data = [[NSClassFromString(@"MCMAppDataContainer") containerWithIdentifier:ident
      createIfNecessary:NO existed:&existed error:nil] url];
  NSString *folder = data.lastPathComponent;
  return folder.length && [[NSUUID alloc] initWithUUIDString:folder] ? folder : nil;
}

static struct ClipboardRestoreState gClipboardRestore;

static void *springBoardServices(void) {
  static void *framework;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    framework = dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices", RTLD_LAZY);
  });
  return framework;
}

static NSString *frontmostApplication(void) {
  void *sbs = springBoardServices();
  if (!sbs) return nil;
  CFStringRef (*copyFront)(void) = dlsym(sbs, "SBSCopyFrontmostApplicationDisplayIdentifier");
  if (!copyFront) return nil;
  CFStringRef ident = copyFront();
  return ident ? CFBridgingRelease(ident) : nil;
}

static void suspendFrontmostApplication(void) {
  void *sbs = springBoardServices();
  if (!sbs) return;
  void (*suspendFront)(void) = dlsym(sbs, "SBSSuspendFrontmostApplication");
  if (suspendFront) suspendFront();
}

static void openClipboard(LSApplicationWorkspace *ws) {
  if (![ws respondsToSelector:@selector(openApplicationWithBundleID:)]) return;
  NSString *previous = frontmostApplication();
  for (NSString *ident in @[@"dev.idroid.install", @"dev.idroid.clip"]) {
    NSString *folder = clipboardContainer(ws, ident);
    if (!folder.length || ![ws openApplicationWithBundleID:ident]) continue;
    clipboard_restore_begin(&gClipboardRestore, previous.UTF8String, ident.UTF8String);
    NSString *selection = [NSString stringWithFormat:@"%@\n%@", ident, folder];
    [selection writeToFile:[kInbox stringByAppendingPathComponent:@".clipboard-client"]
                atomically:YES encoding:NSUTF8StringEncoding error:nil];
    return;
  }
}

static void restoreClipboard(LSApplicationWorkspace *ws) {
  NSString *current = frontmostApplication();
  char target[sizeof gClipboardRestore.previous];
  enum ClipboardRestoreAction action = clipboard_restore_finish(
      &gClipboardRestore, current.UTF8String, target, sizeof target);
  if (action == kClipboardRestoreApp) {
    if (![ws respondsToSelector:@selector(openApplicationWithBundleID:)] ||
        ![ws openApplicationWithBundleID:@(target)])
      suspendFrontmostApplication();
  } else if (action == kClipboardRestoreHome) {
    suspendFrontmostApplication();
  }
}

static BOOL removeHelper(NSString *ident, NSString *appName) {
  pthread_mutex_lock(&g_install_lock);
  LSApplicationProxy *proxy = [NSClassFromString(@"LSApplicationProxy") applicationProxyForIdentifier:ident];
  NSString *path = proxy.bundleURL.path;
  if (![path.lastPathComponent isEqual:appName] || !realDirectory(path)) {
    pthread_mutex_unlock(&g_install_lock);
    return NO;
  }
  NSDictionary *info = installDictionary([path stringByAppendingPathComponent:@"Info.plist"]);
  if (![info[@"CFBundleIdentifier"] isEqual:ident]) {
    pthread_mutex_unlock(&g_install_lock);
    return NO;
  }
  NSString *backup = [path.stringByDeletingLastPathComponent stringByAppendingPathComponent:@".helper-backup"];
  if (!absent(backup) || !moveAside(path, backup)) {
    pthread_mutex_unlock(&g_install_lock);
    return NO;
  }
  if (!rebuildRegistration(ident, nil, NO, nil)) {
    if (moveAside(backup, path)) rebuildRegistration(ident, path, YES, info);
    pthread_mutex_unlock(&g_install_lock);
    return NO;
  }
  BOOL removed = [NSFileManager.defaultManager removeItemAtPath:backup error:nil];
  pthread_mutex_unlock(&g_install_lock);
  return removed;
}

static BOOL canRetireInstall(NSString* entry) {
  if (regularMarker([entry stringByAppendingPathComponent:@".committed"])) return YES;
  return absent([entry stringByAppendingPathComponent:@".previous"]) &&
         (absent([entry stringByAppendingPathComponent:@".install.plist"]) ||
          regularMarker([entry stringByAppendingPathComponent:@".rolled-back"]));
}

static BOOL retireInstall(NSString* entry) {
  if (!canRetireInstall(entry)) return NO;
  NSString* trash = [kTransactions stringByAppendingPathComponent:
      [@".retired-" stringByAppendingString:NSUUID.UUID.UUIDString]];
  if (!moveAside(entry, trash)) return NO;
  [NSFileManager.defaultManager removeItemAtPath:trash error:nil];
  return YES;
}

static NSString* recoverInstall(NSString* entry, NSString** name, ReportInstall report) {
  NSString* path = [entry stringByAppendingPathComponent:@".install.plist"];
  NSDictionary* j = installDictionary(path);
  NSString* ident = j[@"id"];
  if (![ident isKindOfClass:NSString.class] || !ident.length) {
    report(@"recovery", nil);
    return @"Cannot read the installation journal.";
  }
  *name = ident;
  BOOL previous = [j[@"old"] isKindOfClass:NSString.class] && [j[@"old"] length] > 0;
  if (!regularMarker([entry stringByAppendingPathComponent:@".rolled-back"])) {
    report(@"restoring", nil);
    BOOL existed = NO;
    NSURL* dir = [[NSClassFromString(@"MCMAppContainer") containerWithIdentifier:ident
                      createIfNecessary:NO existed:&existed error:nil] url];
    pthread_mutex_lock(&g_install_lock);
    BOOL ok = dir && restoreInstall(entry, j, dir.path, rebuildRegistration) && markInstall(entry, @".rolled-back");
    pthread_mutex_unlock(&g_install_lock);
    if (!ok) {
      report(@"recovery", nil);
      return @"Interrupted install. The installer will retry recovery on restart.";
    }
  }
  report(previous ? @"restored" : @"failed", nil);
  return previous ? @"Installation was interrupted. The previous app was restored." : @"Installation was interrupted.";
}

static NSString* installEntry(NSString* entry, NSString** name, NSString** installedID, NSSet* blocked, BOOL* deferred, ReportInstall report) {
  NSFileManager* fm = NSFileManager.defaultManager;
  if (regularMarker([entry stringByAppendingPathComponent:@".committed"])) return nil;
  if (!absent([entry stringByAppendingPathComponent:@".install.plist"]))
    return recoverInstall(entry, name, report);
  if (!absent([entry stringByAppendingPathComponent:@".previous"])) {
    report(@"recovery", nil);
    return @"Cannot recover the previous app without a journal.";
  }
  report(@"checking", nil);
  NSString* payload = [entry stringByAppendingPathComponent:@"input/Payload"];
  NSArray* apps = [[fm contentsOfDirectoryAtPath:payload error:nil]
      filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"pathExtension == 'app'"]];
  if (apps.count != 1 || !realDirectory(payload) || !appName(apps[0])) return @"The IPA file does not have one app in it.";
  NSString* app = [payload stringByAppendingPathComponent:apps[0]];
  if (!realDirectory(app)) return @"Invalid application directory.";
  *name = [apps[0] stringByDeletingPathExtension];
  NSError* why = nil;
  NSData* plist = [NSData dataWithContentsOfFile:[app stringByAppendingPathComponent:@"Info.plist"] options:0 error:&why];
  NSDictionary* info = plist ? [NSPropertyListSerialization propertyListWithData:plist options:NSPropertyListImmutable
                                                                         format:NULL error:&why] : nil;
  if (![info isKindOfClass:NSDictionary.class])
    return [NSString stringWithFormat:@"Its Info.plist cannot be read (%@).",
                                      why.localizedDescription ?: @"it is not a dictionary"];
  NSString* bundleID = info[@"CFBundleIdentifier"], *exe = info[@"CFBundleExecutable"];
  if (![bundleID isKindOfClass:NSString.class] || !bundleID.length || ![exe isKindOfClass:NSString.class] ||
      !exe.length || ![exe isEqualToString:exe.lastPathComponent])
    return @"Its Info.plist has no bundle identifier or executable.";
  if ([blocked containsObject:bundleID]) {
    *deferred = YES;
    report(@"waiting", nil);
    return nil;
  }
  id shown = info[@"CFBundleDisplayName"] ?: info[@"CFBundleName"];
  if ([shown isKindOfClass:NSString.class]) *name = shown;
  NSString* problem = executableProblem([app stringByAppendingPathComponent:exe]);
  if (problem) return problem;
  chmod(app.fileSystemRepresentation, 0755);
  NSArray<NSString*>* entries = [[fm enumeratorAtPath:app] allObjects];
  NSMutableDictionary<NSString*, id>* infoCache = [NSMutableDictionary dictionary];
  infoCache[app] = info;
  unsigned signedCount = 0;
  NSString* signError = nil;
  BOOL allowResign = ![bundleID isEqual:@"dev.idroid.install"];
  AdhocFrameworkScan sharedFwScan = {NULL, 0, 0};
  BOOL sharedFwScanned = NO;
  for (NSString* rel in entries) {
    @autoreleasepool {
      NSString* full = [app stringByAppendingPathComponent:rel];
      makeExecutable(full);
      enum AdhocSignResult sr =
          signBinary(full, infoCache, allowResign, app, entries, &sharedFwScan, &sharedFwScanned);
      if (sr == ADHOC_SIGN_SIGNED) {
        ++signedCount;
      } else if (sr == ADHOC_SIGN_ERROR) {
        NSLog(@"%@: failed to ad-hoc sign %@", bundleID, rel);
        signError = [NSString stringWithFormat:@"Could not ad-hoc sign %@.", rel];
        break;
      }
    }
  }
  adhoc_fw_scan_free(&sharedFwScan);
  if (signError) return signError;
  if (signedCount > 0) NSLog(@"%@: ad-hoc signed %u unsigned Mach-O binaries", bundleID, signedCount);

  report(@"moving", nil);
  NSError* err = nil;
  NSURL* bundle = container(@"MCMAppContainer", bundleID, &err);
  if (!bundle || !container(@"MCMAppDataContainer", bundleID, &err))
    return [NSString stringWithFormat:@"No container for it: %@", err.localizedDescription];
  if ([bundleID isEqual:@"dev.idroid.install"]) {
    NSString* groupID = @"group.dev.idroid.install.folder";
    NSString* extID = @"dev.idroid.install.folder";
    NSURL* groupURL = container(@"MCMSharedDataContainer", groupID, &err);
    if (!groupURL)
      NSLog(@"Cannot create the Android folder group: %@", err.localizedDescription);
    else if (!container(@"MCMPluginKitPluginDataContainer", extID, &err))
      NSLog(@"Cannot create the Android folder container: %@", err.localizedDescription);
    else if (!registerAppGroup(bundleID, 2 , nil, groupID) ||
             !registerAppGroup(extID, 4 , bundleID, groupID))
      NSLog(@"Cannot register the Android folder group with ContainerManager.");
  }
  LSApplicationWorkspace* ws = [NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace];
  pthread_mutex_lock(&g_install_lock);
  NSString* failure = replaceIPA(kJBRegisteredApps, entry, bundle.path, bundleID, apps[0],
                                [ws applicationIsInstalled:bundleID], info, rebuildRegistration, report);
  pthread_mutex_unlock(&g_install_lock);
  if (!failure) {
    *installedID = bundleID;
    if ([bundleID isEqual:@"dev.idroid.install"] && clipboardContainer(ws, bundleID) &&
        [ws applicationIsInstalled:@"dev.idroid.clip"] &&
        !removeHelper(@"dev.idroid.clip", @"Clip.app"))
      NSLog(@"Could not retire iDroid Clip");
  }
  return failure;
}

static void ensureUicache(void) {
  NSString* uicache = @"/private/var/jb/usr/bin/uicache";
  if (!realDirectory(uicache.stringByDeletingLastPathComponent)) return;
  static NSString* const kUicacheScript =
      @"#!/var/jb/bin/sh\n"
       "PATH=/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:$PATH\n"
       "if [ -p /private/var/mobile/Media/iDroidInbox/.wake ]; then\n"
       "  printf '1' > /private/var/mobile/Media/iDroidInbox/.wake 2>/dev/null || true\n"
       "fi\n"
       "exit 0\n";
  NSString* cur = [NSString stringWithContentsOfFile:uicache encoding:NSUTF8StringEncoding error:nil];
  if (![cur isEqualToString:kUicacheScript]) {
    [kUicacheScript writeToFile:uicache atomically:YES encoding:NSUTF8StringEncoding error:nil];
  }
  chmod(uicache.fileSystemRepresentation, 0755);
}

static BOOL packagesEnabled;

static void registerJBApps(void) {
  if (!packagesEnabled) return;
  ensureUicache();
  pthread_mutex_lock(&g_install_lock);
  LSApplicationWorkspace* ws = [NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace];
  syncJailbreakApps(
      kJBApps, kJBRegisteredApps,
      ^NSURL*(NSString* bundleID, NSError** err) {
        NSURL* b = container(@"MCMAppContainer", bundleID, err);
        if (!b || !container(@"MCMAppDataContainer", bundleID, err)) return nil;
        return b;
      },
      ^enum AdhocSignResult(NSString* binaryPath, NSMutableDictionary<NSString*, id>* infoCache) {
        return signBinary(binaryPath, infoCache, NO, nil, nil, NULL, NULL);
      },
      rebuildRegistration,
      ^BOOL(NSString* bundleID, NSString* expectedPath, NSDictionary* info) {
        return [ws applicationIsInstalled:bundleID] && registeredAt(bundleID, expectedPath, info);
      });
  pthread_mutex_unlock(&g_install_lock);
}

static NSString* installAndReport(NSString* entry, NSString** name, NSSet* blocked, BOOL* deferred) {
  BOOL tracked = trackedInstall(entry);
  if (tracked && completedInstall(entry) && canRetireInstall(entry)) return nil;
  __block NSString* stage = nil;
  ReportInstall report = ^(NSString* state, NSString* detail) {
    if ([state isEqual:stage]) return;
    stage = state;
    NSLog(@"%@ installation %@ %@", entry.lastPathComponent, state, detail ?: @"");
    if (tracked && ![state isEqual:@"restored"] && ![state isEqual:@"failed"] && ![state isEqual:@"recovery"])
      installReceipt(entry, state, detail);
  };
  NSString* installedID = nil;
  NSString* why = installEntry(entry, name, &installedID, blocked, deferred, report);
  if (!tracked || *deferred) return why;
  if (!why) stage = @"installed";
  else if ([stage isEqual:@"checking"]) stage = @"invalid";
  else if ([stage isEqual:@"moving"]) stage = @"failed";
  if (why) NSLog(@"Cannot install %@: %@", *name, why);
  return installReceipt(entry, stage, why ?: installedID) ? nil : why;
}

static void processClaim(NSString* entry, NSMutableSet* blocked) {
  NSString* name = entry.lastPathComponent;
  BOOL deferred = NO;
  NSString* why = installAndReport(entry, &name, blocked, &deferred);
  if (deferred) return;
  if (!retireInstall(entry)) {
    NSString* journal = [entry stringByAppendingPathComponent:@".install.plist"];
    NSString* ident = installDictionary(journal)[@"id"];
    if ([ident isKindOfClass:NSString.class]) [blocked addObject:ident];
  }
  if (why) alert([NSString stringWithFormat:@"Cannot install “%@”", name], why);
}

static void scan(void) {
  NSFileManager* fm = NSFileManager.defaultManager;
  if (mkdir(kTransactions.fileSystemRepresentation, 0700) != 0 && errno != EEXIST) return;
  if (!realDirectory(kTransactions)) return;
  NSMutableSet* blocked = [NSMutableSet set];
  NSMutableArray* ready = [NSMutableArray array];
  NSArray* claims = [fm contentsOfDirectoryAtPath:kTransactions error:nil];
  if (!claims) return;
  for (NSString* n in [claims sortedArrayUsingSelector:@selector(compare:)]) {
    NSString* entry = [kTransactions stringByAppendingPathComponent:n];
    if (!realDirectory(entry)) continue;
    if ([n hasPrefix:@".retired-"] && [[NSUUID alloc] initWithUUIDString:[n substringFromIndex:9]]) {
      [fm removeItemAtPath:entry error:nil];
    } else if (![n hasPrefix:@"."]) {
      if (!absent([entry stringByAppendingPathComponent:@".install.plist"])) {
        @autoreleasepool { processClaim(entry, blocked); }
      } else if (realDirectory([entry stringByAppendingPathComponent:@"input"])) {
        [ready addObject:entry];
      } else {
        rmdir(entry.fileSystemRepresentation);
      }
    }
  }
  for (NSString* entry in ready) {
    @autoreleasepool { processClaim(entry, blocked); }
  }
  NSArray* names = [[fm contentsOfDirectoryAtPath:kInbox error:nil] sortedArrayUsingSelector:@selector(compare:)];
  for (NSString* n in names) {
    if ([n hasPrefix:@"."] || [n hasSuffix:@".part"]) continue;
    @autoreleasepool {
      NSString* drop = [kInbox stringByAppendingPathComponent:n];
      NSString* entry = [kTransactions stringByAppendingPathComponent:n];
      if (!absent([drop stringByAppendingPathComponent:@".previous"])) continue;
      if (claimInstall(drop, entry)) processClaim(entry, blocked);
    }
  }
#ifdef IDROID_HOST_BRIDGE_EMBEDDED
  (void)registerJBApps;
#else
  registerJBApps();
#endif
}

@interface IDroidBluetoothManager : NSObject
+ (instancetype)sharedInstance;
+ (void)setSharedInstanceQueue:(dispatch_queue_t)queue;
- (BOOL)available;
- (BOOL)powered;
- (BOOL)setPowered:(BOOL)powered;
@end

static void turnOffWhenReady(IDroidBluetoothManager *manager, dispatch_queue_t queue, int tries) {
  if ([manager available]) {
    if ([manager powered]) [manager setPowered:NO];
  } else if (tries > 0) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC), queue, ^{
      turnOffWhenReady(manager, queue, tries - 1);
    });
  }
}

static void turnOffGuestBluetooth(void) {
  int supported = 0;
  size_t size = sizeof supported;
  if (sysctlbyname("kern.idroid.bluetooth", &supported, &size, NULL, 0) || !supported) return;
  static dispatch_queue_t queue;
  static dispatch_once_t once;
  dispatch_once(&once, ^{ queue = dispatch_queue_create("dev.idroid.bluetooth", DISPATCH_QUEUE_SERIAL); });
  dispatch_async(queue, ^{
    static IDroidBluetoothManager *manager;
    if (!manager) {
      dlopen("/System/Library/PrivateFrameworks/BluetoothManager.framework/BluetoothManager", RTLD_LAZY);
      Class cls = NSClassFromString(@"BluetoothManager");
      if (![cls respondsToSelector:@selector(setSharedInstanceQueue:)] ||
          ![cls respondsToSelector:@selector(sharedInstance)]) return;
      [cls setSharedInstanceQueue:queue];
      manager = [cls sharedInstance];
    }
    if ([manager respondsToSelector:@selector(available)] && [manager respondsToSelector:@selector(powered)] &&
        [manager respondsToSelector:@selector(setPowered:)])
      turnOffWhenReady(manager, queue, 15);
  });
}

static void runAction(char command) {
  if (command == 'B') { turnOffGuestBluetooth(); return; }
  if (command == 'D') { checkNetwork(); return; }
  if (command == 'R' || command == 'r') {
    const char *what = command == 'R' ? "lock" : "unlock";
    dispatch_async(orientationLockQueue(), ^{
      BOOL boot = gBootOrientationPending;
      gBootOrientationPending = NO;
      int locked = runOrientationHelper(what);
      if (boot && command == 'R' && locked == 0) locked = runOrientationHelper(what);
      if (locked >= 0) reportOrientationLock(locked == 1);
    });
    return;
  }
  if (command == 'C' || command == 'N') {
    IDroidAXServer *server = axSpringBoardServer();
    if (command == 'C' && [server respondsToSelector:@selector(showControlCenter:)])
      [server showControlCenter:YES];
    else if (command == 'N' && [server respondsToSelector:@selector(showNotificationCenter:)])
      [server showNotificationCenter:YES];
    else
      NSLog(@"SpringBoard has no call for the center %c", command);
  }
}

static void watchControls(void) {
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    const char *path = "/dev/idroid-quick-actions";
    struct pollfd p = {open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC), POLLIN, 0};
    while (p.fd >= 0) {
      if (poll(&p, 1, -1) < 0) {
        if (errno == EINTR) continue;
        break;
      }
      if (p.revents & (POLLERR | POLLNVAL)) break;
      if (p.revents & POLLIN) {
        char commands[64];
        ssize_t n = read(p.fd, commands, sizeof commands);
        if (n < 0 && errno != EINTR && errno != EAGAIN) break;
        for (ssize_t i = 0; i < n; ++i) @autoreleasepool { runAction(commands[i]); }
      }
      if (p.revents & POLLHUP) {
        int next;
        do { next = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC); } while (next < 0 && errno == EINTR);
        close(p.fd);
        p.fd = next;
      }
    }
    if (p.fd >= 0) close(p.fd);
    NSLog(@"guest quick action reader stopped");
  });
}

static void repairDpkgStatusVirtualPackages(void) {
  NSString* statusPath = @"/private/var/jb/Library/dpkg/status";
  NSString* status = [NSString stringWithContentsOfFile:statusPath encoding:NSUTF8StringEncoding error:nil];
  if (!status) return;

  NSArray<NSString*>* lines = [status componentsSeparatedByString:@"\n"];
  NSMutableArray<NSString*>* fixed = [NSMutableArray arrayWithCapacity:lines.count + 32];
  for (NSString* line in lines) {
    if ([line hasPrefix:@"Package: "] && fixed.count > 0 && [fixed.lastObject length] > 0) {
      [fixed addObject:@""];
    }
    [fixed addObject:line];
  }
  NSMutableString* out = [[fixed componentsJoinedByString:@"\n"] mutableCopy];
  static NSString* const kPkgs[][3] = {
      {@"firmware", @"27.2.1", @"Virtual iOS firmware version package"},
      {@"cy+os.ios", @"27.2.1", @"Virtual iOS operating system package"},
      {@"cy+cpu.arm64", @"0", @"Virtual arm64 CPU architecture package"},
      {@"org.swift.libswift", @"5.0", @"Virtual Swift runtime package"},
      {@"libkrw0-plugin", @"1.0", @"Virtual libkrw plugin placeholder"},
  };
  for (size_t i = 0; i < sizeof(kPkgs) / sizeof(kPkgs[0]); ++i) {
    NSString* needle = [NSString stringWithFormat:@"Package: %@\n", kPkgs[i][0]];
    if (![out hasPrefix:needle] && ![out containsString:[@"\n" stringByAppendingString:needle]]) {
      if (out.length > 0 && ![out hasSuffix:@"\n\n"]) {
        [out appendString:[out hasSuffix:@"\n"] ? @"\n" : @"\n\n"];
      }
      [out appendFormat:@"Package: %@\nStatus: install ok installed\nPriority: required\n"
                         "Section: System\nMaintainer: iDroid\nArchitecture: iphoneos-arm64\n"
                         "Version: %@\nDescription: %@\n\n",
                        kPkgs[i][0], kPkgs[i][1], kPkgs[i][2]];
    }
  }
  if (![out isEqualToString:status]) {
    [out writeToFile:statusPath atomically:YES encoding:NSUTF8StringEncoding error:nil];
  }
}

static void prepareBootstrap(void) {
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    @autoreleasepool {
      if (!realDirectory(@"/private/var/jb")) return;

      const char* prepScript = "/var/jb/prep_bootstrap.sh";
      struct stat st;
      if (stat(prepScript, &st) == 0) {
        char* argv[] = {(char*)"/var/jb/bin/sh", (char*)prepScript, NULL};
        char* envp[] = {
            (char*)"NO_PASSWORD_PROMPT=1",
            (char*)"PATH=/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:/usr/bin:/bin:/usr/sbin:/sbin",
            NULL,
        };
        pid_t pid = -1;
        int rc = pkgSpawn(&pid, argv[0], NULL, 0, argv, envp);
        if (rc == 0) {
          int status = 0;
          while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
          NSLog(@"prep_bootstrap.sh exited with status %d", status);
        } else {
          NSLog(@"prep_bootstrap.sh spawn failed: %s", strerror(rc));
        }
      }

      repairDpkgStatusVirtualPackages();
    }
  });
}

#ifdef IDROID_HOST_BRIDGE_EMBEDDED
int idroid_orientation_helper_main(const char *what) {
  @autoreleasepool { return orientationLockHelper(what); }
}

void idroid_host_bridge_start(void) {
  (void)prepareBootstrap;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    @autoreleasepool {
      gBootOrientationPending = access(kHomeReady, F_OK) != 0 && errno == ENOENT;
      watchControls();
      watchOrientationLock();
      watchHome();
      dlopen("/System/Library/PrivateFrameworks/MobileContainerManager.framework/MobileContainerManager", RTLD_NOW);
      [NSFileManager.defaultManager createDirectoryAtPath:kInbox withIntermediateDirectories:YES attributes:nil error:nil];
      NSString* wake = [kInbox stringByAppendingPathComponent:@".wake"];
      struct stat st;
      if (lstat(wake.fileSystemRepresentation, &st) != 0 || !S_ISFIFO(st.st_mode)) {
        unlink(wake.fileSystemRepresentation);
        mkfifo(wake.fileSystemRepresentation, 0666);
      }
      int fd = open(wake.fileSystemRepresentation, O_RDWR | O_CLOEXEC);
      if (fd < 0) NSLog(@"%@: %s; looking every 10 s", wake, strerror(errno));
      while (true) {
        scan();
        char buf[64];
        if (fd < 0) sleep(10);
        else {
          ssize_t n = read(fd, buf, sizeof buf);
          if (n < 0 && errno != EINTR) {
            close(fd);
            sleep(1);
            fd = open(wake.fileSystemRepresentation, O_RDWR | O_CLOEXEC);
            continue;
          }
          for (ssize_t i = 0; i < n; ++i) @autoreleasepool {
            if (buf[i] == 'U') {
              if (!removeHelper(@"dev.idroid.install", @"Install.app"))
                alert(@"iDroid", @"Could not uninstall the assistant.");
            } else if (buf[i] == 'C') {
              openClipboard([NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace]);
            } else if (buf[i] == 'c') {
              restoreClipboard([NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace]);
            }
          }
        }
      }
    }
  });
}
#else
int main(int argc, char **argv) {
  if (argc == 3 && strcmp(argv[1], kOrientationHelper) == 0) {
    @autoreleasepool { return orientationLockHelper(argv[2]); }
  }
  @autoreleasepool {
    int enabled = 0;
    size_t size = sizeof enabled;
    packagesEnabled = sysctlbyname("kern.idroid.packages", &enabled, &size, NULL, 0) == 0 &&
                      size == sizeof enabled && enabled == 1;
    gBootOrientationPending = access(kHomeReady, F_OK) != 0 && errno == ENOENT;
    watchControls();
    watchOrientationLock();
    watchHome();
    if (packagesEnabled) prepareBootstrap();
    dlopen("/System/Library/PrivateFrameworks/MobileContainerManager.framework/MobileContainerManager", RTLD_NOW);
    [NSFileManager.defaultManager createDirectoryAtPath:kInbox withIntermediateDirectories:YES attributes:nil error:nil];
    NSString* wake = [kInbox stringByAppendingPathComponent:@".wake"];
    struct stat st;
    if (lstat(wake.fileSystemRepresentation, &st) != 0 || !S_ISFIFO(st.st_mode)) {
      unlink(wake.fileSystemRepresentation);
      mkfifo(wake.fileSystemRepresentation, 0666);
    }
    int fd = open(wake.fileSystemRepresentation, O_RDWR | O_CLOEXEC);
    if (fd < 0) NSLog(@"%@: %s; looking every 10 s", wake, strerror(errno));
    while (true) {
      scan();
      char buf[64];
      if (fd < 0) sleep(10);
      else {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno != EINTR) return 1;
        for (ssize_t i = 0; i < n; ++i) @autoreleasepool {
          if (buf[i] == 'U') {
            if (!removeHelper(@"dev.idroid.install", @"Install.app"))
              alert(@"iDroid", @"Could not uninstall the assistant.");
          } else if (buf[i] == 'C') {
            openClipboard([NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace]);
          } else if (buf[i] == 'c') {
            restoreClipboard([NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace]);
          }
        }
      }
    }
  }
}
#endif
