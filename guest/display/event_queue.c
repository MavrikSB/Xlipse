// SPDX-License-Identifier: GPL-3.0-or-later
typedef void *Object;
typedef void *(*Getter)(Object, void *);
extern Object objc_getClass(const char *);
extern void *sel_registerName(const char *);
extern void *class_getInstanceMethod(Object, void *);
extern signed char class_addMethod(Object, void *, Getter, const char *);
extern Object dispatch_queue_create(const char *, void *);
extern int puts(const char *);

static Object delivery;
static Object queue(Object listener, void *selector) {
  (void)listener;
  (void)selector;
  return delivery;
}

__attribute__((constructor)) static void install(void) {
  Object cls = objc_getClass("IOSurfaceSharedEventListener");
  void *sel = sel_registerName("dispatchQueue");
  if (!cls || class_getInstanceMethod(cls, sel)) return;
  delivery = dispatch_queue_create("dev.idroid.display.shared-events", 0);
  if (delivery && class_addMethod(cls, sel, queue, "@@:"))
    puts("idroid-display: installed shared event queue");
}
