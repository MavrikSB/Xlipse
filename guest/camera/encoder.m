// SPDX-License-Identifier: GPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <unistd.h>

#include "base.h"
#include "encoder.h"




static const void *(*encoderClass)(void);
static OSStatus (*setAttributes)(void *, CFDictionaryRef);
static OSStatus (*emit)(void *, void *, OSStatus, VTEncodeInfoFlags, CMSampleBufferRef);

static atomic_uint configuring;

bool cameraEncoderStarting(void) {
  return atomic_load_explicit(&configuring, memory_order_relaxed) != 0;
}

struct Encoder {
  int socket;
  int width, height;
  void *session;
  CMVideoFormatDescriptionRef format;
  uint8_t *pixels;
  dispatch_queue_t queue;
  dispatch_semaphore_t slots;
  atomic_int failure;

  bool screen;
  bool features;
  int rate;
  int bitrate;
  atomic_int newBitrate;
  int interval, sinceSync;
};

static bool transfer(int fd, void *bytes, size_t count, bool sendFrame) {
  uint8_t *p = bytes;
  while (count) {

    ssize_t n = sendFrame ? send(fd, p, count, 0) : read(fd, p, count);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    p += n;
    count -= n;
  }
  return true;
}



static OSStatus failSession(struct Encoder *e, OSStatus status) {
  int first = 0;
  if (!atomic_compare_exchange_strong(&e->failure, &first, status)) return first;
  shutdown(e->socket, SHUT_RDWR);
  return status;
}

static int invalidate(CFTypeRef object) {
  struct Encoder *e = CMBaseObjectGetDerivedStorage(object);
  if (e->queue) dispatch_sync(e->queue, ^{});
  if (e->socket >= 0) close(e->socket);
  e->socket = -1;
  return 0;
}

static void finalize(CFTypeRef object) {
  struct Encoder *e = CMBaseObjectGetDerivedStorage(object);
  invalidate(object);
  if (e->format) CFRelease(e->format);
  if (e->slots) dispatch_release(e->slots);
  if (e->queue) dispatch_release(e->queue);
  free(e->pixels);
}

static bool connectCodec(struct Encoder *e) {
  int fd = open(e->screen ? "/dev/idroid-screen-encoder" : "/dev/idroid-camera-encoder", O_RDWR | O_CLOEXEC);
  if (fd < 0) return false;
  e->socket = fd;
  struct timeval timeout = {2, 0};
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

  uint32_t ready;
  return !e->screen || transfer(fd, &ready, sizeof(ready), false);
}

static bool configure(struct Encoder *e) {
  atomic_store(&e->newBitrate, 0);
  uint32_t words[] = {htonl(e->width), htonl(e->height), htonl(e->rate), htonl(e->bitrate)};
  int count = e->screen ? 3 : 2;
  size_t sizes[3], total = 0;
  if (!transfer(e->socket, words, (e->screen ? 4 : 2) * sizeof(words[0]), true) ||
      !transfer(e->socket, words, count * sizeof(words[0]), false)) return false;
  for (int i = 0; i < count; ++i) {
    sizes[i] = ntohl(words[i]);
    if (!sizes[i] || sizes[i] > UINT16_MAX) return false;
    total += sizes[i];
  }
  NSMutableData *config = [NSMutableData dataWithLength:total];
  if (!transfer(e->socket, config.mutableBytes, total, false)) return false;
  const uint8_t *params[3] = {config.bytes};
  for (int i = 1; i < count; ++i) params[i] = params[i - 1] + sizes[i - 1];
  e->pixels = malloc(5 + (size_t)e->width * e->height * 3 / 2);
  if (!e->pixels) return false;
  return (e->screen ? CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL, count, params, sizes, 4, NULL, &e->format)
                    : CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL, count, params, sizes, 4, &e->format)) == 0;
}

static int start(CFTypeRef object, void *session, CMVideoDimensions size) {
  struct Encoder *e = CMBaseObjectGetDerivedStorage(object);
  e->width = size.width;
  e->height = size.height;
  e->session = session;

  atomic_fetch_add_explicit(&configuring, 1, memory_order_relaxed);


  bool ready = connectCodec(e) && (e->screen || configure(e));
  atomic_fetch_sub_explicit(&configuring, 1, memory_order_relaxed);
  if (!ready) return kVTVideoEncoderNotAvailableNowErr;
  e->queue = dispatch_queue_create("dev.idroid.video-encoder", DISPATCH_QUEUE_SERIAL);

  e->slots = dispatch_semaphore_create(6);
  NSDictionary *attributes = @{
    (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
    (id)kCVPixelBufferWidthKey : @(size.width),
    (id)kCVPixelBufferHeightKey : @(size.height),
    (id)kCVPixelBufferIOSurfacePropertiesKey : @{}
  };
  return setAttributes(session, (CFDictionaryRef)attributes);
}

static bool sendPixel(struct Encoder *e, CVPixelBufferRef pixel, bool sync) {
  if (CVPixelBufferGetPixelFormatType(pixel) != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
      CVPixelBufferGetWidth(pixel) != e->width || CVPixelBufferGetHeight(pixel) != e->height ||
      CVPixelBufferLockBaseAddress(pixel, kCVPixelBufferLock_ReadOnly)) return false;
  uint8_t *p = e->pixels;
  *p++ = sync;
  if (e->screen) {
    uint32_t bitrate = htonl(atomic_exchange(&e->newBitrate, 0));
    memcpy(p, &bitrate, sizeof(bitrate));
    p += sizeof(bitrate);
  }
  for (int i = 0; i < 2; ++i) {
    const uint8_t *src = CVPixelBufferGetBaseAddressOfPlane(pixel, i);
    size_t stride = CVPixelBufferGetBytesPerRowOfPlane(pixel, i);
    size_t rows = e->height >> i;
    for (size_t y = 0; y < rows; ++y) {
      memcpy(p, src + y * stride, e->width);
      p += e->width;
    }
  }
  CVPixelBufferUnlockBaseAddress(pixel, kCVPixelBufferLock_ReadOnly);
  return transfer(e->socket, e->pixels, p - e->pixels, true);
}


static size_t nextNAL(const uint8_t *p, size_t pos, size_t end) {
  while (pos + 3 <= end) {
    if (!p[pos] && !p[pos + 1] && (p[pos + 2] == 1 ||
        (!p[pos + 2] && pos + 3 < end && p[pos + 3] == 1))) return pos;
    ++pos;
  }
  return end;
}




static CMBlockBufferRef accessUnit(const uint8_t *p, size_t size, bool flags) {
  CMBlockBufferRef block = NULL;
  if (CMBlockBufferCreateEmpty(NULL, 1, 0, &block)) return NULL;
  size_t offset = 0;
  while (offset < size) {
    if (nextNAL(p, offset, size) != offset) goto fail;
    size_t begin = offset + (p[offset + 2] == 1 ? 3 : 4);
    offset = nextNAL(p, begin, size);
    if (offset <= begin) goto fail;
    size_t count = offset - begin, extra = flags && offset == size;
    uint32_t length = htonl(count + extra);
    size_t at = CMBlockBufferGetDataLength(block), whole = 4 + count + extra;
    if (CMBlockBufferAppendMemoryBlock(block, NULL, whole, NULL, NULL, 0, whole, 0) ||
        CMBlockBufferReplaceDataBytes(&length, block, at, 4) ||
        CMBlockBufferReplaceDataBytes(p + begin, block, at + 4, count) ||
        (extra && CMBlockBufferFillDataBytes(0, block, at + 4 + count, extra))) goto fail;
  }
  return block;
fail:
  CFRelease(block);
  return NULL;
}

static OSStatus receiveSample(struct Encoder *e, CMTime pts, CMTime duration,
                         CMSampleBufferRef *out) {
  uint32_t word;
  if (!transfer(e->socket, &word, sizeof(word), false))
    return kVTVideoEncoderMalfunctionErr;
  int32_t length = ntohl(word);
  size_t size = llabs(length);
  if (!size || size > 4 * 1024 * 1024) return kVTVideoEncoderMalfunctionErr;
  NSMutableData *bytes = [NSMutableData dataWithLength:size];
  if (!transfer(e->socket, bytes.mutableBytes, size, false)) return kVTVideoEncoderMalfunctionErr;
  CMBlockBufferRef block = accessUnit(bytes.bytes, size, e->features);
  if (!block) return kVTVideoEncoderMalfunctionErr;
  size_t count = CMBlockBufferGetDataLength(block);
  CMSampleTimingInfo timing = {duration, pts, kCMTimeInvalid};
  CMSampleBufferRef sample = NULL;
  OSStatus status = CMSampleBufferCreateReady(NULL, block, e->format, 1, 1, &timing, 1, &count, &sample);
  CFRelease(block);
  if (status) return status;
  if (length < 0 || e->screen) {
    CFMutableDictionaryRef attachments = (CFMutableDictionaryRef)
        CFArrayGetValueAtIndex(CMSampleBufferGetSampleAttachmentsArray(sample, true), 0);
    if (length < 0) CFDictionarySetValue(attachments, kCMSampleAttachmentKey_NotSync, kCFBooleanTrue);

    if (e->screen)
      CFDictionarySetValue(attachments, kCMSampleAttachmentKey_DependsOnOthers,
                           length < 0 ? kCFBooleanTrue : kCFBooleanFalse);
  }
  *out = sample;
  return 0;
}






static NSString *const kFirstMacroblocksReceived = @"EncoderFirstMbInRecvSlices";

static int encode(CFTypeRef object, void *source, CVPixelBufferRef pixel, CMTime pts, CMTime duration,
                  CFDictionaryRef options, VTEncodeInfoFlags *flags) {
  struct Encoder *e = CMBaseObjectGetDerivedStorage(object);
  NSDictionary *o = (NSDictionary *)options;
  bool sync = [o[(id)kVTEncodeFrameOptionKey_ForceKeyFrame] boolValue] || o[kFirstMacroblocksReceived];


  dispatch_semaphore_wait(e->slots, DISPATCH_TIME_FOREVER);
  OSStatus failure = atomic_load(&e->failure);
  if (!failure && !e->pixels && !configure(e))
    failure = failSession(e, kVTVideoEncoderNotAvailableNowErr);
  if (e->interval > 0 && e->sinceSync >= e->interval) sync = true;
  e->sinceSync = sync ? 1 : e->sinceSync + 1;
  if (!failure && !sendPixel(e, pixel, sync))
    failure = failSession(e, kVTVideoEncoderMalfunctionErr);
  if (failure) {
    dispatch_semaphore_signal(e->slots);
    return failure;
  }
  if (flags) *flags = kVTEncodeInfo_Asynchronous;
  dispatch_async(e->queue, ^{
    @autoreleasepool {
      CMSampleBufferRef sample = NULL;
      OSStatus status = atomic_load(&e->failure);
      if (!status) {
        status = receiveSample(e, pts, duration, &sample);
        if (status) status = failSession(e, status);
      }
      emit(e->session, source, status, kVTEncodeInfo_Asynchronous, sample);
      if (sample) CFRelease(sample);
      dispatch_semaphore_signal(e->slots);
    }
  });
  return 0;
}

static int complete(CFTypeRef object, CMTime until) {
  struct Encoder *e = CMBaseObjectGetDerivedStorage(object);
  dispatch_sync(e->queue, ^{});
  return atomic_load(&e->failure);
}


static OSStatus copySupported(CFTypeRef object, CFDictionaryRef *out) {
  NSDictionary *settable = @{(id)kVTPropertyReadWriteStatusKey : (id)kVTPropertyReadWriteStatus_ReadWrite};
  *out = (CFDictionaryRef)[@{
    (id)kVTCompressionPropertyKey_AverageBitRate : settable,
    (id)kVTCompressionPropertyKey_ExpectedFrameRate : settable,
    (id)kVTCompressionPropertyKey_RealTime : settable,
    (id)kVTCompressionPropertyKey_ProfileLevel : settable,
    (id)kVTCompressionPropertyKey_AllowFrameReordering : settable,
    (id)kVTCompressionPropertyKey_MaxKeyFrameInterval : settable,
    (id)kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration : settable,
    @"NegotiationDetails" : settable,
  } retain];
  return 0;
}

static int copyProperty(CFTypeRef object, CFStringRef key, CFAllocatorRef allocator, CFTypeRef *out) {
  struct Encoder *e = CMBaseObjectGetDerivedStorage(object);
  int value;
  if (CFEqual(key, kVTCompressionPropertyKey_AverageBitRate)) value = e->bitrate;
  else if (CFEqual(key, kVTCompressionPropertyKey_ExpectedFrameRate)) value = e->rate;
  else if (CFEqual(key, kVTCompressionPropertyKey_MaxKeyFrameInterval)) value = e->interval;
  else return kVTPropertyNotSupportedErr;
  *out = CFNumberCreate(allocator, kCFNumberIntType, &value);
  return 0;
}

static int setProperty(CFTypeRef object, CFStringRef key, CFTypeRef value) {
  struct Encoder *e = CMBaseObjectGetDerivedStorage(object);
  bool number = value && CFGetTypeID(value) == CFNumberGetTypeID();
  bool string = value && CFGetTypeID(value) == CFStringGetTypeID();
  int n = number ? [(NSNumber *)value intValue] : 0;
  if (CFEqual(key, kVTCompressionPropertyKey_AverageBitRate)) {
    if (n <= 0) return kVTParameterErr;
    e->bitrate = n;
    atomic_store(&e->newBitrate, n);
  } else if (CFEqual(key, kVTCompressionPropertyKey_ExpectedFrameRate)) {
    if (n > 0 && n <= 240) e->rate = n;
  } else if (CFEqual(key, kVTCompressionPropertyKey_MaxKeyFrameInterval)) {
    if (!number || n < 0) return kVTParameterErr;
    e->interval = n;
  } else if (CFEqual(key, kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration)) {
    if (!number || [(NSNumber *)value doubleValue] != 0) return kVTParameterErr;
  } else if (CFEqual(key, kVTCompressionPropertyKey_ProfileLevel)) {

    if (!string || ![(NSString *)value hasPrefix:@"HEVC_Main_"]) return kVTParameterErr;
  } else if (CFEqual(key, CFSTR("NegotiationDetails"))) {

    e->features = string && [(NSString *)value length] && ![(NSString *)value isEqualToString:@"FLS"];
  } else if (!CFEqual(key, kVTCompressionPropertyKey_RealTime) &&
             !CFEqual(key, kVTCompressionPropertyKey_AllowFrameReordering)) {
    return kVTPropertyNotSupportedErr;
  }
  return 0;
}

static int create(OSType type, CFAllocatorRef allocator, CFTypeRef *out) {
  static const struct Base cameraBase = {.version = 1, .storage = sizeof(struct Encoder),
                                        .invalidate = invalidate, .finalize = finalize};
  static const struct Base screenBase = {.version = 1, .storage = sizeof(struct Encoder),
                                        .invalidate = invalidate, .finalize = finalize,
                                        .copy = copyProperty, .set = setProperty};
  static const struct Methods {
    uintptr_t version;
    typeof(start) *begin;
    typeof(encode) *frame;
    typeof(complete) *finish;
    typeof(copySupported) *supported;
    void *properties, *serializable;
  } cameraMethods = {1, start, encode, complete, NULL, NULL, NULL},
    screenMethods = {1, start, encode, complete, copySupported, NULL, NULL};
  static const struct Table camera = {NULL, &cameraBase, &cameraMethods};
  static const struct Table screen = {NULL, &screenBase, &screenMethods};
  bool isScreen = type == kCMVideoCodecType_HEVC;
  int rc = CMDerivedObjectCreate(allocator, isScreen ? &screen : &camera, encoderClass(), out);
  if (!rc) {
    struct Encoder *e = CMBaseObjectGetDerivedStorage(*out);
    e->socket = -1;
    atomic_init(&e->failure, 0);
    atomic_init(&e->newBitrate, 0);
    e->screen = isScreen;
    e->rate = 60;
    e->bitrate = 10 * 1000 * 1000;
  }
  return rc;
}

void registerVideoEncoder(OSType codec, NSString *identifier) {
  OSStatus (*reg)(OSType, CFDictionaryRef, typeof(create) *) = dlsym(RTLD_DEFAULT, "VTRegisterVideoEncoderWithInfo");
  encoderClass = dlsym(RTLD_DEFAULT, "VTVideoEncoderGetClassID");
  setAttributes = dlsym(RTLD_DEFAULT, "VTEncoderSessionSetPixelBufferAttributes");
  emit = dlsym(RTLD_DEFAULT, "VTEncoderSessionEmitEncodedFrame");
  if (!reg || !encoderClass || !setAttributes || !emit) return;
  @autoreleasepool {
    NSMutableDictionary *info = [NSMutableDictionary dictionaryWithDictionary:@{@"VTRating": @500, @"VTIsHardwareAccelerated": @YES}];
    if (identifier) info[@"CMClassImplementationID"] = identifier;
    reg(codec, (CFDictionaryRef)info, create);
  }
}
