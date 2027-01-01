// SPDX-License-Identifier: GPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

struct Box { double x, y, width, height; };
static const double kWidth = 402, kIsland = 95, kCentre = 74.5, kFont = 16, kHeight = 36.67;
static const double kGap = 2, kContent = 28;
static const double kStockIslandWidth = 126, kStockIslandAreaY = 13.16;
static Class (*originalProvider)(id, SEL, id, id);
static struct Box (*originalNotch)(id, SEL);
static double (*originalLeading)(id, SEL), (*originalTrailing)(id, SEL);
static double (*originalIslandFontSize)(id, SEL);
static Class split, dynamicSplit, islandBar;
static bool besideIsland;
static double across;
static double line;
static double holeWidth, holeHeight;
static double areaScale;

static bool ours(id provider) { return across > 0 && object_getClass(provider) == split; }

static Class ourProvider(id screen) {
  struct Box r = ((struct Box (*)(id, SEL))objc_msgSend)(screen, sel_registerName("bounds"));
  across = r.width < r.height ? r.width : r.height;
  areaScale = ((double (*)(id, SEL))objc_msgSend)(screen, sel_registerName("scale"));
  return split;
}

static bool hasIsland(void) {
  bool (*answer)(id) = (bool (*)(id))dlsym(RTLD_DEFAULT, "MGGetBoolAnswer");
  return answer && answer(@"DeviceSupportsDynamicIsland");
}

static bool isDynamicSplit(Class cls) {
  if (!cls) return false;
  if (dynamicSplit) {
    for (Class c = cls; c; c = class_getSuperclass(c))
      if (c == dynamicSplit) return true;
    return false;
  }
  return cls == islandBar || strstr(class_getName(cls), "DynamicSplit") != NULL;
}

static Class provider(id self, SEL cmd, id screen, id info) {
  bool island = hasIsland();
  besideIsland = line > 0 && islandBar && island;
  if (besideIsland) return ourProvider(screen), islandBar;
  if (line > 0 && !island) return ourProvider(screen);
  Class orig = originalProvider(self, cmd, screen, info);
  if (island && islandBar && !isDynamicSplit(orig)) {
    besideIsland = true;
    return ourProvider(screen), islandBar;
  }
  return orig ?: ourProvider(screen);
}

static struct Box notch(id self, SEL cmd) {
  struct Box r = originalNotch(self, cmd);
  if (!ours(self)) return r;
  double width = kIsland * across / kWidth;
  return (struct Box){(across - width) / 2, 0, width, (line > 0 ? line : 24) + 7.74};
}

static double leading(id self, SEL cmd) {
  return ours(self) ? kCentre * across / kWidth : originalLeading(self, cmd);
}

static double trailing(id self, SEL cmd) {
  return ours(self) ? kCentre * across / kWidth : originalTrailing(self, cmd);
}

static double fontSize(id self, SEL cmd) { return across > 0 ? kFont * across / kWidth : 15; }

static double islandFontSize(id self, SEL cmd) {
  return across > 0 ? kFont * across / kWidth : originalIslandFontSize(self, cmd);
}

struct Extent { double width, height; };
struct Insets { double top, leading, bottom, trailing; };
static struct Extent (*originalSensors)(id, SEL);
static struct Insets (*originalInsets)(id, SEL);

static double sensorScale(id self) {
  return ((double (*)(id, SEL))objc_msgSend)(self, sel_registerName("_deviceMainScreenScale"));
}

static struct Extent island(double wide, double scale) {
  double width = kIsland * wide / kWidth, height = kHeight * wide / kWidth;
  if (height > 2 * (line - kGap)) height = 2 * (line - kGap);
  if (height < kContent) height = kContent;
  if (height < holeHeight + 2 * kGap) height = holeHeight + 2 * kGap;
  if (width < holeWidth + 4 * kGap) width = holeWidth + 4 * kGap;
  return (struct Extent){__builtin_round(width * scale / 2) * 2 / scale,
                         __builtin_round(height * scale / 2) * 2 / scale};
}

static double contentScale;

static struct Extent sensors(id self, SEL cmd) {
  struct Extent points = ((struct Extent (*)(id, SEL))objc_msgSend)(self, sel_registerName("_deviceNativeScreenSizeInPoints"));
  double scale = sensorScale(self), wide = points.width < points.height ? points.width : points.height;
  if (!(scale > 0 && wide > 0)) return originalSensors(self, cmd);
  struct Extent size = island(wide, scale);
  contentScale = size.height < kHeight ? size.height / kHeight : 1;
  return size;
}

static struct Insets insets(id self, SEL cmd) {
  struct Insets i = originalInsets(self, cmd);
  double scale = sensorScale(self);
  double top = line - sensors(self, sel_registerName("sensorRegionSize")).height / 2;
  if (scale > 0) i.top = top > 0 ? __builtin_round(top * scale) / scale : 0;
  return i;
}

static struct Box (*originalFrame)(id, SEL, struct Box);

static struct Box sensorFrame(id self, SEL cmd, struct Box bounds) {
  struct Box r = originalFrame(self, cmd, bounds);
  static signed char pill = -1;
  if (pill < 0) {
    id defaults = ((id (*)(id, SEL))objc_msgSend)((id)objc_lookUpClass("NSUserDefaults"), sel_registerName("standardUserDefaults"));
    pill = ((BOOL (*)(id, SEL, id))objc_msgSend)(defaults, sel_registerName("boolForKey:"), @"SBAlwaysRenderSystemApertureFillOnGPU");
  }
  if (pill || ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("_currentFirstElement"))) return r;
  return (struct Box){r.x + (r.width - holeWidth) / 2, line - holeHeight / 2, holeWidth, holeHeight};
}

struct Transform { double m[16]; };
static void (*originalContent)(id, SEL);

static void content(id self, SEL cmd) {
  originalContent(self, cmd);
  id element = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("elementView"));
  BOOL card = element && ((id (*)(id, SEL))objc_msgSend)(element, sel_registerName("customTransformView")) == self;
  double by = card || contentScale <= 0 || contentScale > 1 ? 1 : contentScale;
  struct Transform t = {{by, 0, 0, 0, 0, by, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
  id layer = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("layer"));
  ((void (*)(id, SEL, struct Transform))objc_msgSend)(layer, sel_registerName("setSublayerTransform:"), t);
}

static struct Box (*originalArea)(id, SEL);

static struct Box area(id self, SEL cmd) {
  struct Box r = originalArea(self, cmd);
  if (!besideIsland || !(r.x > 0) || r.width < r.height || r.y + r.height > 80) return r;
  if (line > 0) {
    struct Extent size = island(across, areaScale);
    return (struct Box){(across - size.width) / 2, line + 3.4 - size.height / 2, size.width, size.height};
  }
  double w = r.y > 0 ? r.width : kStockIslandWidth;
  double h = r.y > 0 ? r.height : kHeight;
  double y = r.y > 0 ? r.y : kStockIslandAreaY;
  double x = across > w ? (across - w) / 2 : r.x;
  return (struct Box){x, y, w, h};
}

static bool returns(Class cls, const char *name, const char *type) {
  Method m = class_getInstanceMethod(cls, sel_registerName(name));
  return m && !strcmp(method_getTypeEncoding(m), type);
}

static void *replace(Class cls, const char *name, void *with) {
  return (void *)method_setImplementation(class_getInstanceMethod(cls, sel_registerName(name)), (IMP)with);
}

__attribute__((constructor)) static void installStatusBar(void) {
  Class fixed = objc_lookUpClass("STUIStatusBarVisualProvider_FixedSplit");
  split = objc_lookUpClass("STUIStatusBarVisualProvider_Split1170_Wide");
  const char *select = "visualProviderSubclassForScreen:visualProviderInfo:";
  if (!fixed || !split || !returns(object_getClass(fixed), select, "#32@0:8@16@24") ||
      !returns(fixed, "notchRect", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8") ||
      !returns(fixed, "leadingCenteringEdgeInset", "d16@0:8") ||
      !returns(fixed, "trailingCenteringEdgeInset", "d16@0:8") ||
      !returns(object_getClass(split), "baseFontSize", "d16@0:8")) return;
  const char *camera = getenv("IDROID_CAMERA_HOLE");
  double hole[3] = {0};
  for (int i = 0; camera && i < 3; ++i) {
    char *end = NULL;
    hole[i] = strtod(camera, &end);
    camera = *end == ',' ? end + 1 : NULL;
  }
  double minIsland = hole[2] + 2 * kGap;
  if (minIsland < kContent) minIsland = kContent;
  if (hole[0] >= 12 && hole[0] <= 36 && hole[1] > 0 && hole[1] <= 130 &&
      hole[2] > 0 && hole[2] <= kHeight && minIsland <= 2 * (hole[0] - kGap) + 0.02) {
    line = hole[0];
    holeWidth = hole[1];
    holeHeight = hole[2];
  }
  Class island = objc_lookUpClass("STUIStatusBarVisualProvider_DynamicSplitMediumSmallIsland");
  Class shape = objc_lookUpClass("UISDisplaySingleRectShape");
  if (island && shape && returns(object_getClass(island), "baseFontSize", "d16@0:8") &&
      returns(shape, "rect", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8")) {
    dynamicSplit = objc_lookUpClass("STUIStatusBarVisualProvider_DynamicSplit");
    islandBar = island;
    originalArea = replace(shape, "rect", area);
    Method font = class_getInstanceMethod(object_getClass(island), sel_registerName("baseFontSize"));
    originalIslandFontSize = (double (*)(id, SEL))method_getImplementation(font);
    class_replaceMethod(object_getClass(island), sel_registerName("baseFontSize"), (IMP)islandFontSize, "d16@0:8");
  }
  originalNotch = replace(fixed, "notchRect", notch);
  originalLeading = replace(fixed, "leadingCenteringEdgeInset", leading);
  originalTrailing = replace(fixed, "trailingCenteringEdgeInset", trailing);
  class_addMethod(object_getClass(split), sel_registerName("baseFontSize"), (IMP)fontSize, "d16@0:8");
  originalProvider = replace(object_getClass(fixed), select, provider);
  if (!(line > 0)) return;
  Class metrics = objc_lookUpClass("SBUISystemApertureLayoutMetrics");
  if (!metrics || !returns(metrics, "sensorRegionSize", "{CGSize=dd}16@0:8") ||
      !returns(metrics, "minimumScreenEdgeInsets", "{NSDirectionalEdgeInsets=dddd}16@0:8") ||
      !returns(metrics, "_deviceNativeScreenSizeInPoints", "{CGSize=dd}16@0:8") ||
      !returns(metrics, "_deviceMainScreenScale", "d16@0:8")) return;
  Class controller = objc_lookUpClass("SBSystemApertureViewController");
  if (!controller || !returns(controller, "_currentFirstElement", "@16@0:8") ||
      !returns(controller, "_frameForSensorRegionInBounds:",
               "{CGRect={CGPoint=dd}{CGSize=dd}}48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16")) return;
  originalFrame = replace(controller, "_frameForSensorRegionInBounds:", sensorFrame);
  originalSensors = replace(metrics, "sensorRegionSize", sensors);
  originalInsets = replace(metrics, "minimumScreenEdgeInsets", insets);
  Class side = objc_lookUpClass("_SAUIProvidedViewContainerView"), element = objc_lookUpClass("SAUIElementView");
  if (side && element && returns(side, "layoutSubviews", "v16@0:8") && returns(side, "elementView", "@16@0:8") &&
      returns(element, "customTransformView", "@16@0:8"))
    originalContent = replace(side, "layoutSubviews", content);
}
