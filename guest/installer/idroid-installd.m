// SPDX-License-Identifier: GPL-3.0-or-later

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#include <crt_externs.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <notify.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

extern int proc_pidpath(int pid, void* buffer, uint32_t buffersize);
extern int proc_pidinfo(int pid, int flavor, uint64_t arg, void* buffer, int buffersize);
extern int proc_listpids(uint32_t type, uint32_t typeinfo, void* buffer, int buffersize);

#include "adhoc_sign.h"
#import "install_transaction.h"
#import "install_registration.h"
#import "network_check.h"

@interface LSApplicationWorkspace : NSObject
+ (instancetype)defaultWorkspace;
- (BOOL)openApplicationWithBundleID:(NSString *)identifier;
- (BOOL)_LSPrivateRebuildApplicationDatabasesForSystemApps:(BOOL)system internal:(BOOL)internal user:(BOOL)user;
- (BOOL)openSensitiveURL:(NSURL*)url withOptions:(NSDictionary*)options;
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
static const char kHomeReady[] = "/private/var/idroid/home-ready";
static pthread_mutex_t g_install_lock = PTHREAD_MUTEX_INITIALIZER;

static void registerJBApps(void);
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






static const char kSelf[] = "/usr/libexec/idroid-installd";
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
  int err = posix_spawn(&pid, kSelf, NULL, NULL, argv, *_NSGetEnviron());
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
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      @autoreleasepool { registerJBApps(); }
    });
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






static enum AdhocSignResult signBinary(NSString* path, NSMutableDictionary<NSString*, id>* cache,
                                         BOOL allowResign) {
  NSString* dir = path.stringByDeletingLastPathComponent;
  NSDictionary* info = bundleInfo(dir, cache);
  NSString* ident = info ? info[@"CFBundleIdentifier"] : path.lastPathComponent;
  id exe = info[@"CFBundleExecutable"];
  BOOL main = [exe isKindOfClass:NSString.class] && [exe isEqualToString:path.lastPathComponent] &&
              ([dir.pathExtension isEqualToString:@"app"] || [dir.pathExtension isEqualToString:@"appex"]);
  struct AdhocSignInfo sign = {ident.UTF8String, kSideloadTeam, NULL, 0, NULL, 0, !allowResign};
  uint8_t *xml = NULL, *der = NULL;
  if (main && !adhoc_app_entitlements(kSideloadTeam, ident.UTF8String, &xml, &sign.ents_xml_len, &der,
                                      &sign.ents_der_len))
    return ADHOC_SIGN_ERROR;
  sign.ents_xml = xml;
  sign.ents_der = der;
  enum AdhocSignResult result = adhoc_sign_file_info(path.fileSystemRepresentation, &sign);
  free(xml);
  free(der);
  if (main && result == ADHOC_SIGN_SIGNED)
    NSLog(@"%@: signed with the keychain access group %s.%@", path.lastPathComponent, kSideloadTeam, ident);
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

static void openClipboard(LSApplicationWorkspace *ws) {
  if (![ws respondsToSelector:@selector(openApplicationWithBundleID:)]) return;
  for (NSString *ident in @[@"dev.idroid.install", @"dev.idroid.clip"]) {
    NSString *folder = clipboardContainer(ws, ident);
    if (!folder.length || ![ws openApplicationWithBundleID:ident]) continue;
    NSString *selection = [NSString stringWithFormat:@"%@\n%@", ident, folder];
    [selection writeToFile:[kInbox stringByAppendingPathComponent:@".clipboard-client"]
                atomically:YES encoding:NSUTF8StringEncoding error:nil];
    return;
  }
}

static BOOL removeHelper(NSString *ident, NSString *appName) {
  LSApplicationProxy *proxy = [NSClassFromString(@"LSApplicationProxy") applicationProxyForIdentifier:ident];
  NSString *path = proxy.bundleURL.path;
  if (![path.lastPathComponent isEqual:appName] || !realDirectory(path)) return NO;
  NSDictionary *info = installDictionary([path stringByAppendingPathComponent:@"Info.plist"]);
  if (![info[@"CFBundleIdentifier"] isEqual:ident]) return NO;
  NSString *backup = [path.stringByDeletingLastPathComponent stringByAppendingPathComponent:@".helper-backup"];
  if (!absent(backup) || !moveAside(path, backup)) return NO;
  if (!rebuildRegistration(ident, nil, NO, nil)) {
    if (moveAside(backup, path)) rebuildRegistration(ident, path, YES, info);
    return NO;
  }
  return [NSFileManager.defaultManager removeItemAtPath:backup error:nil];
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
    if (!dir || !restoreInstall(entry, j, dir.path, rebuildRegistration) || !markInstall(entry, @".rolled-back")) {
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
  for (NSString* rel in entries) {
    @autoreleasepool {
      NSString* full = [app stringByAppendingPathComponent:rel];
      chmod(full.fileSystemRepresentation, 0755);
      enum AdhocSignResult sr = signBinary(full, infoCache, allowResign);
      if (sr == ADHOC_SIGN_SIGNED) {
        ++signedCount;
      } else if (sr == ADHOC_SIGN_ERROR) {
        NSLog(@"%@: failed to ad-hoc sign %@", bundleID, rel);
        signError = [NSString stringWithFormat:@"Could not ad-hoc sign %@.", rel];
        break;
      }
    }
  }
  if (signError) return signError;
  if (signedCount > 0) NSLog(@"%@: ad-hoc signed %u unsigned Mach-O binaries", bundleID, signedCount);

  report(@"moving", nil);
  pthread_mutex_lock(&g_install_lock);
  NSError* err = nil;
  NSURL* bundle = container(@"MCMAppContainer", bundleID, &err);
  if (!bundle || !container(@"MCMAppDataContainer", bundleID, &err)) {
    pthread_mutex_unlock(&g_install_lock);
    return [NSString stringWithFormat:@"No container for it: %@", err.localizedDescription];
  }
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
  NSString* failure = replaceInstall(entry, bundle.path, bundleID, apps[0], [ws applicationIsInstalled:bundleID],
                                     info, rebuildRegistration, report);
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

static void registerJBApps(void) {
  NSFileManager* fm = NSFileManager.defaultManager;
  NSArray<NSString*>* items = [fm contentsOfDirectoryAtPath:kJBApps error:nil];
  if (!items.count) return;

  pthread_mutex_lock(&g_install_lock);
  LSApplicationWorkspace* ws = [NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace];
  bool needRebuild = false;

  for (NSString* item in items) {
    if (![item.pathExtension isEqualToString:@"app"]) continue;
    @autoreleasepool {
      NSString* srcApp = [kJBApps stringByAppendingPathComponent:item];
      NSData* plist = [NSData dataWithContentsOfFile:[srcApp stringByAppendingPathComponent:@"Info.plist"] options:0 error:nil];
      NSDictionary* info = plist ? [NSPropertyListSerialization propertyListWithData:plist options:NSPropertyListImmutable
                                                                             format:NULL error:nil] : nil;
      if (![info isKindOfClass:NSDictionary.class]) continue;
      NSString* bundleID = info[@"CFBundleIdentifier"];
      NSString* exe = info[@"CFBundleExecutable"];
      if (![bundleID isKindOfClass:NSString.class] || ![exe isKindOfClass:NSString.class]) continue;

      struct stat srcSt;
      if (stat([srcApp stringByAppendingPathComponent:exe].fileSystemRepresentation, &srcSt) != 0) continue;

      NSError* err = nil;
      NSURL* bundle = container(@"MCMAppContainer", bundleID, &err);
      if (!bundle || !container(@"MCMAppDataContainer", bundleID, &err)) {
        NSLog(@"JB app %@: container failed: %@", bundleID, err.localizedDescription);
        continue;
      }

      NSString* dstApp = [bundle.path stringByAppendingPathComponent:item];
      struct stat dstSt;
      bool upToDate = (stat([dstApp stringByAppendingPathComponent:exe].fileSystemRepresentation, &dstSt) == 0 &&
                       dstSt.st_size == srcSt.st_size && dstSt.st_mtime >= srcSt.st_mtime);
      if (upToDate && [ws applicationIsInstalled:bundleID]) continue;

      if (!upToDate) {
        for (NSString* old in [fm contentsOfDirectoryAtPath:bundle.path error:nil]) {
          if ([old.pathExtension isEqualToString:@"app"])
            [fm removeItemAtPath:[bundle.path stringByAppendingPathComponent:old] error:nil];
        }
        if (![fm copyItemAtPath:srcApp toPath:dstApp error:&err]) {
          NSLog(@"JB app %@: copy failed: %@", bundleID, err.localizedDescription);
          continue;
        }
        chmod(dstApp.fileSystemRepresentation, 0755);
        NSMutableDictionary<NSString*, id>* infoCache = [NSMutableDictionary dictionary];
        infoCache[dstApp] = info;
        unsigned signedCount = 0;
        for (NSString* rel in [[fm enumeratorAtPath:dstApp] allObjects]) {
          @autoreleasepool {
            NSString* full = [dstApp stringByAppendingPathComponent:rel];
            chmod(full.fileSystemRepresentation, 0755);
            if (signBinary(full, infoCache, ![bundleID isEqual:@"dev.idroid.install"]) == ADHOC_SIGN_SIGNED) ++signedCount;
          }
        }
        if (signedCount > 0) NSLog(@"JB app %@: ad-hoc signed %u Mach-O file(s)", bundleID, signedCount);
      }
      needRebuild = true;
      NSLog(@"JB app %@ staged from %@", bundleID, srcApp);
    }
  }

  if (needRebuild) {
    NSDate* t0 = [NSDate date];
    [ws _LSPrivateRebuildApplicationDatabasesForSystemApps:YES internal:NO user:NO];
    NSLog(@"JB apps registered, LaunchServices rebuilt in %.1f s", -t0.timeIntervalSinceNow);
  }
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
  registerJBApps();
}

static void runAction(char command) {
  if (command == 'D') { checkNetwork(); return; }
  if (command == 'R' || command == 'r') {
    const char *what = command == 'R' ? "lock" : "unlock";
    dispatch_async(orientationLockQueue(), ^{
      
      int locked = runOrientationHelper(what);
      if (locked >= 0) reportOrientationLock(locked == 1);
    });
    return;
  }
  if (command == 'C' || command == 'N') {
    
    IDroidAXServer *server = axSpringBoardServer();
    BOOL ok = command == 'C'
        ? ([server respondsToSelector:@selector(showControlCenter:)] && [server showControlCenter:YES])
        : ([server respondsToSelector:@selector(showNotificationCenter:)] && [server showNotificationCenter:YES]);
    if (!ok) alert(@"Guest quick actions", @"SpringBoard could not open the requested center.");
    return;
  }
  if (command=='E') {
    void *ax=dlopen("/usr/lib/libAccessibility.dylib",RTLD_LAZY);
    void (*enable)(Boolean)=ax?dlsym(ax,"_AXSAssistiveTouchSetEnabled"):NULL;
    if (enable) {
      CFStringRef domain=CFSTR("com.apple.Accessibility"), user=CFSTR("mobile");
      for (NSString *key in @[@"AssistiveTouchEnabled", @"AssistiveTouchUIEnabled"])
        CFPreferencesSetValue((__bridge CFStringRef)key,kCFBooleanTrue,domain,user,kCFPreferencesAnyHost);
      CFPreferencesSynchronize(domain,user,kCFPreferencesAnyHost);
      enable(true);
      void (*enableUI)(Boolean)=dlsym(ax,"_AXSAssistiveTouchSetUIEnabled");
      if(enableUI) enableUI(true);
      CFStringRef *changed=(CFStringRef*)dlsym(ax,"kAXSAssistiveTouchEnabledNotification");
      if(changed && *changed) CFNotificationCenterPostNotification(CFNotificationCenterGetDarwinNotifyCenter(),*changed,NULL,NULL,true);
      return;
    }
    command='A';
  }
  NSString *page = command=='W' ? @"WIFI" : command=='L' ? @"Privacy&path=LOCATION" : command=='A' ? @"ACCESSIBILITY&path=TOUCH_REACHABILITY_TITLE/AIR_TOUCH_TITLE" : nil;
  if (!page) return;
  NSURL *url = [NSURL URLWithString:[@"prefs:root=" stringByAppendingString:page]];
  dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices",RTLD_LAZY);
  LSApplicationWorkspace *ws=[NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace];
  BOOL ok=[ws respondsToSelector:@selector(openSensitiveURL:withOptions:)] && [ws openSensitiveURL:url withOptions:@{}];
  if(!ok) {
    void *framework=dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices",RTLD_LAZY);
    Boolean (*openSettingsURL)(CFURLRef,Boolean)=framework?dlsym(framework,"SBSOpenSensitiveURLAndUnlock"):NULL;
    if(openSettingsURL) {
      openSettingsURL((__bridge CFURLRef)url, false);
    }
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

static const char kPkgSock[] = "/private/var/idroid/pkgd.sock";
static const uint32_t kPkgMagic = 0x4944504Bu;
static const uint32_t kPkgMaxArgs = 256u;
static const uint32_t kPkgMaxArgLen = 16384u;
static const size_t kPkgMaxTotalBytes = 256u * 1024u;

static BOOL pkgWriteAll(int fd, const void* buf, size_t len) {
  const uint8_t* p = (const uint8_t*)buf;
  while (len > 0) {
    ssize_t n = write(fd, p, len);
    if (n < 0) {
      if (errno == EINTR) continue;
      return NO;
    }
    p += (size_t)n;
    len -= (size_t)n;
  }
  return YES;
}

static BOOL pkgReadAll(int fd, void* buf, size_t len) {
  uint8_t* p = (uint8_t*)buf;
  while (len > 0) {
    ssize_t n = read(fd, p, len);
    if (n < 0) {
      if (errno == EINTR) continue;
      return NO;
    }
    if (n == 0) return NO;
    p += (size_t)n;
    len -= (size_t)n;
  }
  return YES;
}

static void pkgSendFrame(int fd, uint8_t tag, const void* data, uint32_t len) {
  uint8_t hdr[5];
  hdr[0] = tag;
  memcpy(hdr + 1, &len, sizeof len);
  if (!pkgWriteAll(fd, hdr, sizeof hdr)) return;
  if (len > 0) (void)pkgWriteAll(fd, data, len);
}

static void pkgSendExit(int fd, int32_t code) {
  pkgSendFrame(fd, 'X', &code, sizeof code);
}

static void pkgSendError(int fd, const char* msg) {
  pkgSendFrame(fd, 'E', msg, (uint32_t)strlen(msg));
  pkgSendExit(fd, 1);
}

static BOOL authenticatePkgPeer(int cfd) {
  int32_t peerPid = 0;
  socklen_t plen = sizeof peerPid;
  if (getsockopt(cfd, 0 , 2 , &peerPid, &plen) != 0 ||
      plen != sizeof peerPid || peerPid <= 1) {
    return NO;
  }

  char peerRaw[PATH_MAX];
  if (proc_pidpath(peerPid, peerRaw, (uint32_t)sizeof peerRaw) <= 0) return NO;
  char peerReal[PATH_MAX];
  if (!realpath(peerRaw, peerReal)) return NO;

  const char* kContainerPrefix = "/private/var/containers/Bundle/Application/";
  const char* kJbAppsPrefix = "/private/var/jb/Applications/";
  const char* kHelperSuffix = "/Sileo.app/giveMeRoot";
  size_t len = strlen(peerReal);
  size_t sufLen = strlen(kHelperSuffix);
  if (len <= sufLen || strcmp(peerReal + len - sufLen, kHelperSuffix) != 0) return NO;
  if (strncmp(peerReal, kContainerPrefix, strlen(kContainerPrefix)) != 0 &&
      strncmp(peerReal, kJbAppsPrefix, strlen(kJbAppsPrefix)) != 0) {
    return NO;
  }

  size_t bundleLen = len - strlen("/giveMeRoot");
  NSString* bundleDir = [[NSString alloc] initWithBytes:peerReal length:bundleLen encoding:NSUTF8StringEncoding];
  if (!bundleDir) return NO;
  NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:[bundleDir stringByAppendingPathComponent:@"Info.plist"]];
  NSString* bid = [info isKindOfClass:NSDictionary.class] ? info[@"CFBundleIdentifier"] : nil;
  if (![bid isKindOfClass:NSString.class] || ![bid isEqualToString:@"org.coolstar.SileoStore"]) {
    return NO;
  }

  uint32_t shortInfo[16] = {0};
  if (proc_pidinfo(peerPid, 13, 0, shortInfo, (int)sizeof shortInfo) < 16) return NO;
  int32_t ppid = (int32_t)shortInfo[1];
  if (ppid <= 1) return NO;

  char parentRaw[PATH_MAX];
  if (proc_pidpath(ppid, parentRaw, (uint32_t)sizeof parentRaw) <= 0) return NO;
  char parentReal[PATH_MAX];
  if (!realpath(parentRaw, parentReal)) return NO;

  NSString* expectedParent = [bundleDir stringByAppendingPathComponent:@"Sileo"];
  return strcmp(parentReal, expectedParent.fileSystemRepresentation) == 0;
}

static BOOL pkgHasDotDot(const char* p) {
  if (!p || p[0] != '/') return YES;
  const char* cur = p;
  while (*cur) {
    while (*cur == '/') ++cur;
    const char* seg = cur;
    while (*cur && *cur != '/') ++cur;
    size_t slen = (size_t)(cur - seg);
    if (slen == 2 && seg[0] == '.' && seg[1] == '.') return YES;
  }
  return NO;
}

static const char* pkgNormalizePath(const char* p) {
  if (strncmp(p, "/private/var/", 13) == 0 || strncmp(p, "/private/tmp/", 13) == 0 ||
      strcmp(p, "/private/tmp") == 0) {
    return p + 8;
  }
  return p;
}

static BOOL pkgMatchesDir(const char* norm, const char* dir) {
  size_t dlen = strlen(dir);
  return strncmp(norm, dir, dlen) == 0 && (norm[dlen] == '/' || norm[dlen] == '\0');
}

static BOOL pkgIsWritablePath(const char* p) {
  if (pkgHasDotDot(p)) return NO;
  const char* n = pkgNormalizePath(p);
  if (!(pkgMatchesDir(n, "/var/jb/etc/apt") ||
        pkgMatchesDir(n, "/var/jb/var/lib/apt") ||
        pkgMatchesDir(n, "/var/jb/var/cache/apt") ||
        pkgMatchesDir(n, "/var/jb/Library/dpkg") ||
        pkgMatchesDir(n, "/var/jb/tmp"))) {
    return NO;
  }
  char probe[PATH_MAX];
  if (snprintf(probe, sizeof probe, "%s", p) >= (int)sizeof probe) return NO;
  char resolved[PATH_MAX];
  while (!realpath(probe, resolved)) {
    char* slash = strrchr(probe, '/');
    if (!slash || slash == probe) return NO;
    *slash = '\0';
  }
  const char* rn = pkgNormalizePath(resolved);
  return pkgMatchesDir(rn, "/var/jb/etc/apt") ||
         pkgMatchesDir(rn, "/var/jb/var/lib/apt") ||
         pkgMatchesDir(rn, "/var/jb/var/cache/apt") ||
         pkgMatchesDir(rn, "/var/jb/Library/dpkg") ||
         pkgMatchesDir(rn, "/var/jb/tmp");
}

static BOOL pkgIsReadableSourcePath(const char* p) {
  if (pkgIsWritablePath(p)) return YES;
  if (pkgHasDotDot(p)) return NO;
  const char* n = pkgNormalizePath(p);
  return pkgMatchesDir(n, "/var/mobile/Containers/Data/Application") ||
         pkgMatchesDir(n, "/tmp");
}

static BOOL pkgIsValidChmodMode(const char* m) {
  if (!m || !m[0]) return NO;
  size_t len = strlen(m);
  if (len >= 3 && len <= 4) {
    BOOL octal = YES;
    for (size_t i = 0; i < len; ++i) {
      if (m[i] < '0' || m[i] > '7') { octal = NO; break; }
    }
    if (octal) return YES;
  }
  const char* p = m;
  while (*p == 'u' || *p == 'g' || *p == 'o' || *p == 'a') ++p;
  if (*p != '+' && *p != '-' && *p != '=') return NO;
  ++p;
  if (!*p) return NO;
  while (*p) {
    if (*p != 'r' && *p != 'w' && *p != 'x' && *p != 'X') return NO;
    ++p;
  }
  return YES;
}

static void pkgKillByExactPath(const char* const* targets, size_t nTargets) {
  int bytes = proc_listpids(1 , 0, NULL, 0);
  if (bytes <= 0) return;
  size_t count = (size_t)bytes / sizeof(int32_t) + 32;
  int32_t* pids = (int32_t*)calloc(count, sizeof(int32_t));
  if (!pids) return;
  int got = proc_listpids(1, 0, pids, (int)(count * sizeof(int32_t)));
  size_t n = got > 0 ? (size_t)got / sizeof(int32_t) : 0;
  size_t hits = 0;
  for (size_t t = 0; t < nTargets; ++t) {
    for (size_t i = 0; i < n; ++i) {
      if (pids[i] <= 1) continue;
      BOOL dup = NO;
      for (size_t h = 0; h < hits; ++h)
        if (pids[h] == pids[i]) dup = YES;
      if (dup) continue;
      char p[PATH_MAX];
      if (proc_pidpath(pids[i], p, (uint32_t)sizeof p) > 0) {
        if (strcmp(p, targets[t]) == 0 ||
            (strcmp(targets[t], "Sileo") == 0 && strstr(p, "/Sileo.app/Sileo") != NULL)) {
          pids[hits++] = pids[i];
        }
      }
    }
  }
  for (size_t h = 0; h < hits; ++h) kill(pids[h], SIGTERM);
  for (int grace = 0; grace < 20; ++grace) {
    BOOL alive = NO;
    for (size_t h = 0; h < hits; ++h)
      if (kill(pids[h], 0) == 0) alive = YES;
    if (!alive) break;
    usleep(100000);
  }
  for (size_t h = 0; h < hits; ++h) kill(pids[h], SIGKILL);
  free(pids);
}

static void pkgRestartSpringBoard(void) {
  static const char* const kTargets[] = {
      "/System/Library/CoreServices/SpringBoard.app/SpringBoard",
  };
  pkgKillByExactPath(kTargets, 1);
}

static void pkgRestartUserspace(void) {
  static const char* const kTargets[] = {
      "/Applications/Preferences.app/Preferences",
      "/System/Library/CoreServices/SpringBoard.app/SpringBoard",
      "Sileo",
  };
  pkgKillByExactPath(kTargets, 3);
}

static BOOL pkgHighPipe(int ends[2]) {
  int raw[2];
  if (pipe(raw) != 0) return NO;
  for (int i = 0; i < 2; ++i) {
    ends[i] = fcntl(raw[i], F_DUPFD_CLOEXEC, 10);
    close(raw[i]);
  }
  if (ends[0] >= 0 && ends[1] >= 0) return YES;
  if (ends[0] >= 0) close(ends[0]);
  if (ends[1] >= 0) close(ends[1]);
  return NO;
}

static int pkgRunAllowedBinary(int cfd, const char* binPath, char* const* argv) {
  int pipes[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
  for (int i = 0; i < 3; ++i) {
    if (!pkgHighPipe(pipes[i])) {
      for (int k = 0; k < i; ++k) { close(pipes[k][0]); close(pipes[k][1]); }
      pkgSendError(cfd, "idroid-pkgd: pipe failed\n");
      return 1;
    }
  }

  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_adddup2(&fa, pipes[0][1], STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&fa, pipes[1][1], STDERR_FILENO);
  posix_spawn_file_actions_adddup2(&fa, pipes[2][1], 5);
  posix_spawn_file_actions_addopen(&fa, 6, "/dev/null", O_RDWR, 0);
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);

  char* envp[] = {
      (char*)"PATH=/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:/usr/bin:/bin:/usr/sbin:/sbin",
      (char*)"HOME=/var/root",
      (char*)"TMPDIR=/var/jb/tmp",
      (char*)"TERM=dumb",
      NULL,
  };

  pid_t child = -1;
  int rc = posix_spawn(&child, binPath, &fa, &attr, argv, envp);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&attr);
  for (int i = 0; i < 3; ++i) close(pipes[i][1]);
  if (rc != 0) {
    for (int i = 0; i < 3; ++i) close(pipes[i][0]);
    char msg[160];
    snprintf(msg, sizeof msg, "idroid-pkgd: spawn %s failed: %s\n", binPath, strerror(rc));
    pkgSendError(cfd, msg);
    return 1;
  }

  static const uint8_t kTags[3] = {'O', 'E', 'S'};
  struct pollfd pfds[3] = {
      {pipes[0][0], POLLIN, 0},
      {pipes[1][0], POLLIN, 0},
      {pipes[2][0], POLLIN, 0},
  };
  int openCount = 3;
  uint8_t buf[4096];
  while (openCount > 0) {
    int pr = poll(pfds, 3, -1);
    if (pr < 0) {
      if (errno == EINTR) continue;
      break;
    }
    for (int i = 0; i < 3; ++i) {
      if (pfds[i].fd < 0 || !pfds[i].revents) continue;
      if (pfds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
        ssize_t n = read(pfds[i].fd, buf, sizeof buf);
        if (n > 0) {
          pkgSendFrame(cfd, kTags[i], buf, (uint32_t)n);
        } else if (n == 0 || (n < 0 && errno != EINTR)) {
          close(pfds[i].fd);
          pfds[i].fd = -1;
          --openCount;
        }
      }
    }
  }
  for (int i = 0; i < 3; ++i)
    if (pfds[i].fd >= 0) close(pfds[i].fd);

  int status = 0;
  while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
  int32_t code = WIFEXITED(status) ? WEXITSTATUS(status) : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1);
  pkgSendExit(cfd, code);
  return code;
}

static const char* pkgResolveCommandName(const char* raw) {
  if (!raw || !raw[0]) return NULL;
  if (!strchr(raw, '/')) return raw;
  static const char* const kPrefixes[] = {
      "/var/jb/usr/bin/",
      "/private/var/jb/usr/bin/",
      "/var/jb/bin/",
      "/private/var/jb/bin/",
      "/var/jb/usr/sbin/",
      "/private/var/jb/usr/sbin/",
      "/var/jb/sbin/",
      "/private/var/jb/sbin/",
      "/usr/bin/",
      "/bin/",
      "/usr/sbin/",
      "/sbin/",
  };
  for (size_t i = 0; i < sizeof(kPrefixes) / sizeof(kPrefixes[0]); ++i) {
    size_t plen = strlen(kPrefixes[i]);
    if (strncmp(raw, kPrefixes[i], plen) == 0 && raw[plen] && !strchr(raw + plen, '/')) {
      return raw + plen;
    }
  }
  return NULL;
}

static void handlePkgClient(int cfd) {
  if (!authenticatePkgPeer(cfd)) {
    NSLog(@"pkgd: rejected unauthorized peer");
    pkgSendError(cfd, "idroid-pkgd: unauthorized caller\n");
    close(cfd);
    return;
  }

  uint32_t hdr[2] = {0, 0};
  if (!pkgReadAll(cfd, hdr, sizeof hdr) || hdr[0] != kPkgMagic || hdr[1] == 0 || hdr[1] > kPkgMaxArgs) {
    pkgSendError(cfd, "idroid-pkgd: invalid request\n");
    close(cfd);
    return;
  }

  uint32_t argc = hdr[1];
  char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
  if (!argv) {
    close(cfd);
    return;
  }

  size_t total = 0;
  BOOL ok = YES;
  for (uint32_t i = 0; i < argc; ++i) {
    uint32_t len = 0;
    if (!pkgReadAll(cfd, &len, sizeof len) || len > kPkgMaxArgLen || total + len > kPkgMaxTotalBytes) {
      ok = NO;
      break;
    }
    argv[i] = (char*)malloc((size_t)len + 1);
    if (!argv[i] || (len > 0 && !pkgReadAll(cfd, argv[i], len))) {
      ok = NO;
      break;
    }
    argv[i][len] = '\0';
    total += len;
  }

  if (!ok) {
    pkgSendError(cfd, "idroid-pkgd: truncated request\n");
    goto done;
  }

  const char* cmd = pkgResolveCommandName(argv[0]);
  if (!cmd) {
    pkgSendError(cfd, "idroid-pkgd: command not permitted\n");
    goto done;
  }

  if (strcmp(cmd, "whoami") == 0) {
    if (argc != 1) {
      pkgSendError(cfd, "idroid-pkgd: invalid whoami arguments\n");
    } else {
      pkgSendFrame(cfd, 'O', "root\n", 5);
      pkgSendExit(cfd, 0);
    }
    goto done;
  }

  if (strcmp(cmd, "uicache") == 0) {
    @autoreleasepool { registerJBApps(); }
    pkgSendExit(cfd, 0);
    goto done;
  }

  if (strcmp(cmd, "sbreload") == 0) {
    if (argc != 1) {
      pkgSendError(cfd, "idroid-pkgd: invalid sbreload arguments\n");
    } else {
      pkgRestartSpringBoard();
      pkgSendExit(cfd, 0);
    }
    goto done;
  }

  if (strcmp(cmd, "ldrestart") == 0 || strcmp(cmd, "reboot") == 0 ||
      strcmp(cmd, "userspace_reboot") == 0) {
    BOOL argsOk = (argc == 1) || (argc == 2 && strcmp(cmd, "reboot") == 0 && strcmp(argv[1], "-q") == 0);
    if (!argsOk) {
      pkgSendError(cfd, "idroid-pkgd: invalid reboot arguments\n");
    } else {
      pkgRestartUserspace();
      pkgSendExit(cfd, 0);
    }
    goto done;
  }

  if (strcmp(cmd, "launchctl") == 0) {
    BOOL allowReload = NO;
    BOOL userspace = NO;
    if (argc >= 2 && strcmp(argv[1], "reboot") == 0) {
      allowReload = YES;
      userspace = YES;
    } else if (argc >= 3 && (strcmp(argv[1], "kickstart") == 0 || strcmp(argv[1], "stop") == 0)) {
      for (uint32_t i = 2; i < argc; ++i) {
        if (strcasestr(argv[i], "SpringBoard") != NULL) { allowReload = YES; break; }
      }
    }
    if (!allowReload) {
      pkgSendError(cfd, "idroid-pkgd: launchctl action not permitted\n");
    } else {
      if (userspace) pkgRestartUserspace();
      else pkgRestartSpringBoard();
      pkgSendExit(cfd, 0);
    }
    goto done;
  }

  static const char* const kPkgManagers[] = {
      "apt-get", "apt", "dpkg", "dpkg-deb", "dpkg-query", "dpkg-divert", "dpkg-trigger",
  };
  for (size_t i = 0; i < sizeof(kPkgManagers) / sizeof(kPkgManagers[0]); ++i) {
    if (strcmp(cmd, kPkgManagers[i]) == 0) {
      char binPath[128];
      snprintf(binPath, sizeof binPath, "/var/jb/usr/bin/%s", cmd);
      char* orig0 = argv[0];
      argv[0] = binPath;
      pkgRunAllowedBinary(cfd, binPath, argv);
      argv[0] = orig0;
      goto done;
    }
  }

  static const char* const kScopedFileOps[] = {
      "mv", "cp", "rm", "mkdir", "chmod", "touch", "ln",
  };
  BOOL isFileOp = NO;
  for (size_t i = 0; i < sizeof(kScopedFileOps) / sizeof(kScopedFileOps[0]); ++i) {
    if (strcmp(cmd, kScopedFileOps[i]) == 0) { isFileOp = YES; break; }
  }
  if (isFileOp) {
    uint32_t posIdx[kPkgMaxArgs];
    uint32_t nPos = 0;
    BOOL afterDashDash = NO;
    for (uint32_t i = 1; i < argc; ++i) {
      if (!afterDashDash && strcmp(argv[i], "--") == 0) { afterDashDash = YES; continue; }
      if (!afterDashDash && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (argv[i][1] == '-') {
          pkgSendError(cfd, "idroid-pkgd: flag not permitted\n");
          goto done;
        }
        for (const char* f = argv[i] + 1; *f; ++f) {
          if (*f != 'f' && *f != 'r' && *f != 'R' && *f != 'p' && *f != 'v' &&
              *f != 'n' && *f != 's' && *f != 'i' && *f != 'a') {
            pkgSendError(cfd, "idroid-pkgd: flag not permitted\n");
            goto done;
          }
        }
        continue;
      }
      posIdx[nPos++] = i;
    }

    BOOL allowed = NO;
    if (strcmp(cmd, "mv") == 0 || strcmp(cmd, "cp") == 0) {
      if (nPos >= 2 && pkgIsWritablePath(argv[posIdx[nPos - 1]])) {
        allowed = YES;
        for (uint32_t k = 0; k + 1 < nPos; ++k) {
          if (!pkgIsReadableSourcePath(argv[posIdx[k]])) { allowed = NO; break; }
        }
      }
    } else if (strcmp(cmd, "ln") == 0) {
      if (nPos == 2 && pkgIsWritablePath(argv[posIdx[0]]) && pkgIsWritablePath(argv[posIdx[1]])) {
        allowed = YES;
      }
    } else if (strcmp(cmd, "chmod") == 0) {
      if (nPos >= 2 && pkgIsValidChmodMode(argv[posIdx[0]])) {
        allowed = YES;
        for (uint32_t k = 1; k < nPos; ++k) {
          if (!pkgIsWritablePath(argv[posIdx[k]])) { allowed = NO; break; }
        }
      }
    } else {
      if (nPos >= 1) {
        allowed = YES;
        for (uint32_t k = 0; k < nPos; ++k) {
          if (!pkgIsWritablePath(argv[posIdx[k]])) { allowed = NO; break; }
        }
      }
    }

    if (!allowed) {
      pkgSendError(cfd, "idroid-pkgd: path outside package-manager directories\n");
      goto done;
    }

    char binPath[128];
    snprintf(binPath, sizeof binPath, "/var/jb/usr/bin/%s", cmd);
    char* orig0 = argv[0];
    argv[0] = binPath;
    pkgRunAllowedBinary(cfd, binPath, argv);
    argv[0] = orig0;
    goto done;
  }

  pkgSendError(cfd, "idroid-pkgd: command not permitted\n");

done:
  for (uint32_t i = 0; i < argc; ++i) free(argv[i]);
  free(argv);
  close(cfd);
}

static void watchPkgService(void) {
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    mkdir("/private/var/idroid", 0755);
    unlink(kPkgSock);
    int sfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sfd >= 0) fcntl(sfd, F_SETFD, FD_CLOEXEC);
    if (sfd < 0) {
      NSLog(@"pkgd: socket failed: %s", strerror(errno));
      return;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", kPkgSock);
    if (bind(sfd, (struct sockaddr*)&addr, sizeof addr) != 0) {
      NSLog(@"pkgd: bind %s failed: %s", kPkgSock, strerror(errno));
      close(sfd);
      return;
    }
    chmod(kPkgSock, 0666);
    if (listen(sfd, 16) != 0) {
      NSLog(@"pkgd: listen failed: %s", strerror(errno));
      close(sfd);
      return;
    }
    for (;;) {
      int cfd = accept(sfd, NULL, NULL);
      if (cfd < 0) {
        if (errno == EINTR) continue;
        break;
      }
      fcntl(cfd, F_SETFD, FD_CLOEXEC);
      int one = 1;
      setsockopt(cfd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
      dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool { handlePkgClient(cfd); }
      });
    }
    close(sfd);
  });
}

int main(int argc, char **argv) {
  if (argc == 3 && strcmp(argv[1], kOrientationHelper) == 0) {
    @autoreleasepool { return orientationLockHelper(argv[2]); }
  }
  @autoreleasepool {
    watchControls();
    watchPkgService();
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
        if (n < 0 && errno != EINTR) return 1;
        if (n > 0 && memchr(buf, 'U', n)) @autoreleasepool {
          if (!removeHelper(@"dev.idroid.install", @"Install.app"))
            alert(@"iDroid", @"Could not uninstall the assistant.");
        } else if (n > 0 && memchr(buf, 'C', n)) @autoreleasepool {
          openClipboard([NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace]);
        }
      }
    }
  }
}
