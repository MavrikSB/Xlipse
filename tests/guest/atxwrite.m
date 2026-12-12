// SPDX-License-Identifier: GPL-3.0-or-later

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

static uint32_t pixel(size_t x, size_t y) {
  return x < 64 && y < 64 ? 0xffff0000u : 0xfff2f2f7u;
}

static long astc_bytes(NSData* file) {
  const uint8_t* b = (const uint8_t*)file.bytes;
  for (NSUInteger i = 8; i + 12 <= file.length; i++)
    if (memcmp(b + i, "astc", 4) == 0 || memcmp(b + i, "ASTC", 4) == 0) {
      uint32_t n;
      memcpy(&n, b + i + 4, 4);
      return (long)n;
    }
  return -1;
}

static uint32_t read_back(NSData* file, size_t x, size_t y) {
  CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)file, NULL);
  CGImageRef image = src ? CGImageSourceCreateImageAtIndex(src, 0, NULL) : NULL;
  if (src) CFRelease(src);
  if (!image) return 0;
  size_t w = CGImageGetWidth(image), h = CGImageGetHeight(image);
  CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(NULL, w, h, 8, 0, srgb,
                                           kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
  CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
  const uint8_t* bits = (const uint8_t*)CGBitmapContextGetData(ctx);
  uint32_t v = ((const uint32_t*)(bits + y * CGBitmapContextGetBytesPerRow(ctx)))[x];
  CGContextRelease(ctx);
  CGColorSpaceRelease(srgb);
  CGImageRelease(image);
  return v;
}

static void write_atx(CGImageRef image, const char* name, NSDictionary* options) {
  if (!image) {
    printf("atxwrite: %s: no image\n", name);
    return;
  }
  NSMutableData* data = [NSMutableData data];
  CGImageDestinationRef dst =
      CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data, CFSTR("com.apple.atx"), 1, NULL);
  if (!dst) {
    printf("atxwrite: %s: no ATX destination\n", name);
    return;
  }
  CGImageDestinationAddImage(dst, image, (__bridge CFDictionaryRef)options);
  bool ok = CGImageDestinationFinalize(dst);
  CFRelease(dst);
  NSString* path = [NSString stringWithFormat:@"/private/var/tmp/atxwrite-%s.ktx", name];
  [data writeToFile:path atomically:NO];
  printf("atxwrite: %s: finalize %s, %lu bytes, ASTC data %ld bytes (%s); read back: top left %08x, "
         "middle %08x\n",
         name, ok ? "ok" : "failed", (unsigned long)data.length, astc_bytes(data), path.UTF8String,
         read_back(data, 10, 10), read_back(data, CGImageGetWidth(image) / 2, CGImageGetHeight(image) / 2));
}

int main(int argc, char** argv) {
  @autoreleasepool {
    size_t w = argc > 2 ? (size_t)atol(argv[1]) : 1170, h = argc > 2 ? (size_t)atol(argv[2]) : 2532;

    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(NULL, w, h, 8, 0, srgb,
                                             kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    uint8_t* bits = (uint8_t*)CGBitmapContextGetData(ctx);
    size_t bpr = CGBitmapContextGetBytesPerRow(ctx);
    for (size_t y = 0; y < h; y++)
      for (size_t x = 0; x < w; x++) ((uint32_t*)(bits + y * bpr))[x] = pixel(x, y);
    CGImageRef bitmap = CGBitmapContextCreateImage(ctx);
    write_atx(bitmap, "bitmap", nil);
    CGImageRelease(bitmap);
    CGContextRelease(ctx);
    CGColorSpaceRelease(srgb);

    NSDictionary* props = @{
      (id)kIOSurfaceWidth : @(w),
      (id)kIOSurfaceHeight : @(h),
      (id)kIOSurfaceBytesPerElement : @4,
      (id)kIOSurfacePixelFormat : @(0x42475241),
    };
    IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!surface) {
      printf("atxwrite: no IOSurface\n");
      return 1;
    }
    IOSurfaceLock(surface, 0, NULL);
    uint8_t* base = (uint8_t*)IOSurfaceGetBaseAddress(surface);
    size_t sbpr = IOSurfaceGetBytesPerRow(surface);
    for (size_t y = 0; y < h; y++)
      for (size_t x = 0; x < w; x++) ((uint32_t*)(base + y * sbpr))[x] = pixel(x, y);
    IOSurfaceUnlock(surface, 0, NULL);
    dlopen("/System/Library/PrivateFrameworks/UIKitCore.framework/UIKitCore", RTLD_NOW);
    CGImageRef (*from_surface)(IOSurfaceRef) =
        (CGImageRef(*)(IOSurfaceRef))dlsym(RTLD_DEFAULT, "UICreateCGImageFromIOSurface");
    if (!from_surface) {
      printf("atxwrite: no UICreateCGImageFromIOSurface\n");
      return 1;
    }
    CGImageRef image = from_surface(surface);
    write_atx(image, "surface", nil);
    CFStringRef* pre_twiddle = (CFStringRef*)dlsym(RTLD_DEFAULT, "kCGImagePropertyASTCPreTwiddle");
    if (pre_twiddle)
      write_atx(image, "surface-gpu-layout", @{(__bridge id)*pre_twiddle : @YES});
    else
      printf("atxwrite: no kCGImagePropertyASTCPreTwiddle\n");
    if (image) CGImageRelease(image);
    CFRelease(surface);
    printf("atxwrite: done\n");
  }
  return 0;
}
