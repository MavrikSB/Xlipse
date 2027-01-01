// SPDX-License-Identifier: GPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <dispatch/dispatch.h>
#include <string.h>

#define TELL(type, ...) ((type(*)(id, SEL, ##__VA_ARGS__))objc_msgSend)
static id ask(id object, const char *name) { return TELL(id)(object, sel_registerName(name)); }

enum { kShown = 0, kHidden = 2 };
enum { kAll = 0, kSome = 1, kNone = 2 };

static BOOL keeps(id list) { return !TELL(BOOL)(list, sel_registerName("isEditing")); }

static void (*originalSet)(id, SEL, long, id, id);

static long (*originalFor)(id, SEL, id, id);

static long visibilityHere(id self, SEL cmd, id icon, id metrics) {
  if (!keeps(self) || TELL(long)(self, sel_registerName("cellVisibility")) == kNone)
    return originalFor(self, cmd, icon, metrics);
  return TELL(long)(self, sel_registerName("iconContentVisibility")) == kHidden ? kHidden : kShown;
}

static void setHere(id self, SEL cmd, long visibility, id visible, id prefetched) {
  long now = TELL(long)(self, sel_registerName("cellVisibility"));
  if (visibility == kAll || (visibility == kNone && now == kNone) || !ask(self, "window") || !keeps(self)) {
    originalSet(self, cmd, visibility, visible, prefetched);
    return;
  }
  if (visibility == kNone || !visible) visible = ask((id)NSClassFromString(@"NSIndexSet"), "indexSet");
  id kept = ask(self, "prefetchedGridCellIndexes"), before = ask(self, "visibleGridCellIndexes");
  if (now == kSome && kept && before && TELL(BOOL, id)(before, sel_registerName("isEqualToIndexSet:"), visible) &&
      TELL(unsigned long)(kept, sel_registerName("count"))) {
    originalSet(self, cmd, kSome, visible, kept);
    return;
  }
  id rest = ask(ask(self, "prefetchableGridCellIndexes"), "mutableCopy");
  if (!rest) {
    originalSet(self, cmd, visibility, visible, prefetched);
    return;
  }
  TELL(void, id)(rest, sel_registerName("removeIndexes:"), visible);
  originalSet(self, cmd, kSome, visible, rest);
  ask(rest, "release");
}

static void (*originalPage)(id, SEL, long);
static void (*originalHome)(id, SEL, long);
static SEL setContent;
static id gone;
static long home, hides;
static BOOL late;

static void tellGone(void *hide) {
  if (home != kHidden || (long)hide != hides) return;
  late = YES;
  id lists = ask(gone, "allObjects");
  ask(gone, "removeAllObjects");
  for (unsigned long i = 0, all = TELL(unsigned long)(lists, sel_registerName("count")); i < all; ++i)
    originalPage(TELL(id, unsigned long)(lists, sel_registerName("objectAtIndex:"), i), setContent, kHidden);
}

static void homeHere(id self, SEL cmd, long visibility) {
  BOOL goes = visibility == kHidden && home != kHidden;
  home = visibility;
  if (home != kHidden) late = NO;
  originalHome(self, cmd, visibility);
  if (goes)
    dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), (void *)++hides, tellGone);
}

static void pageHere(id self, SEL cmd, long visibility) {
  if (visibility != kHidden) {
    TELL(void, id)(gone, sel_registerName("removeObject:"), self);
  } else if (!late && keeps(self) && TELL(long)(self, sel_registerName("contentVisibility")) != kHidden) {
    TELL(void, id)(gone, sel_registerName("addObject:"), self);
    return;
  }
  originalPage(self, cmd, visibility);
}

static void (*originalBegin)(id, SEL, BOOL, BOOL);
static void (*originalEnd)(id, SEL, BOOL);
static BOOL stays(id today, BOOL visible) { return !visible && keeps(ask(today, "listView")); }
static void beginHere(id self, SEL cmd, BOOL visible, BOOL animated) {
  if (!stays(self, visible)) originalBegin(self, cmd, visible, animated);
}
static void endHere(id self, SEL cmd, BOOL visible) {
  if (!stays(self, visible)) originalEnd(self, cmd, visible);
}

static unsigned long (*originalMost)(id, SEL);
static unsigned long mostHere(id self, SEL cmd) { return keeps(self) ? 0 : originalMost(self, cmd); }

static Method typed(Class owner, const char *name, const char *type) {
  Method method = class_getInstanceMethod(owner, sel_registerName(name));
  return method && !strcmp(method_getTypeEncoding(method), type) ? method : NULL;
}

__attribute__((constructor)) static void installIconKeeping(void) {
  @autoreleasepool {
    Class list = NSClassFromString(@"SBIconListView");
    Method set = typed(list, "setCellVisibility:visibleGridCellIndexes:prefetchedGridCellIndexes:", "v40@0:8q16@24@32");
    Method each = typed(list, "contentVisibilityForIcon:metrics:", "Q32@0:8@16@24");
    if (!set || !each || !typed(list, "isEditing", "B16@0:8") || !typed(list, "cellVisibility", "q16@0:8") ||
        !typed(list, "contentVisibility", "Q16@0:8") || !typed(list, "iconContentVisibility", "Q16@0:8") ||
        !typed(list, "prefetchableGridCellIndexes", "@16@0:8") || !typed(list, "prefetchedGridCellIndexes", "@16@0:8") ||
        !typed(list, "visibleGridCellIndexes", "@16@0:8"))
      return;
    originalFor = (void *)method_setImplementation(each, (IMP)visibilityHere);
    setContent = sel_registerName("setContentVisibility:");
    Method page = typed(list, "setContentVisibility:", "v24@0:8Q16");
    Method whole = typed(NSClassFromString(@"SBHIconManager"), "setContentVisibility:", "v24@0:8Q16");
    if (page && whole) {
      gone = ask(ask((id)NSClassFromString(@"NSHashTable"), "weakObjectsHashTable"), "retain");
      originalPage = (void *)method_setImplementation(page, (IMP)pageHere);
      originalHome = (void *)method_setImplementation(whole, (IMP)homeHere);
      Class today = NSClassFromString(@"SBTodayViewController");
      Method begin = typed(today, "_beginAppearanceTransitionForChildViewControllersToVisible:animated:", "v24@0:8B16B20");
      Method end = typed(today, "_endAppearanceTransitionForChildViewControllersToVisible:", "v20@0:8B16");
      if (begin && end && typed(today, "listView", "@16@0:8")) {
        originalBegin = (void *)method_setImplementation(begin, (IMP)beginHere);
        originalEnd = (void *)method_setImplementation(end, (IMP)endHere);
      }
    }
    Class folder = NSClassFromString(@"SBFolderView");
    Method most = typed(folder, "effectiveMaximumPrefetchedCellCount", "Q16@0:8");
    if (most && typed(folder, "isEditing", "B16@0:8")) originalMost = (void *)method_setImplementation(most, (IMP)mostHere);
    originalSet = (void *)method_setImplementation(set, (IMP)setHere);
  }
}
