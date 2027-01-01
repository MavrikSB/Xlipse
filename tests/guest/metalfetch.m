// SPDX-License-Identifier: GPL-3.0-or-later

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#include <mach/mach_time.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(const char* what, NSError* error) {
  printf("metalfetch: %s%s%s\n", what, error ? ": " : "", error ? error.localizedDescription.UTF8String : "");
  return 1;
}

static int ascending(const void* a, const void* b) {
  const double x = *(const double*)a, y = *(const double*)b;
  return (x > y) - (x < y);
}

static double percentile(const double* sorted, int count, double share) {
  return sorted[(int)ceil(share * count) - 1];
}

static void print_times(const char* what, double* ms, int count) {
  qsort(ms, count, sizeof *ms, ascending);
  printf("metalfetch: %s: p50 %.3f ms, p95 %.3f ms, least %.3f ms, most %.3f ms (%d rounds)\n", what,
         percentile(ms, count, 0.5), percentile(ms, count, 0.95), ms[0], ms[count - 1], count);
}

int main(int argc, char** argv) {
  @autoreleasepool {
    const NSUInteger width = argc > 2 ? atoi(argv[1]) : 512, height = argc > 2 ? atoi(argv[2]) : 512;
    const MTLPixelFormat format = argc > 3 ? (MTLPixelFormat)atoi(argv[3]) : MTLPixelFormatRGBA16Float;
    const int cells = argc > 4 ? atoi(argv[4]) : 4, rounds = argc > 5 ? atoi(argv[5]) : 3;
    const BOOL heaped = argc > 6 && atoi(argv[6]);
    const BOOL three = argc > 7 && atoi(argv[7]);
    const BOOL over_surface = argc > 8 && atoi(argv[8]);
    const BOOL short_pass = argc > 9 && atoi(argv[9]);
    const BOOL overlap = argc > 10 && atoi(argv[10]);
    const BOOL plain = argc > 11 && atoi(argv[11]);
    const BOOL mixed = argc > 12 && atoi(argv[12]);
    const BOOL noseed = argc > 13 && atoi(argv[13]);
    const BOOL blended = argc > 14 && atoi(argv[14]);
    const BOOL read0 = three && argc > 15 && atoi(argv[15]);
    const int tiles = read0 && argc > 16 ? atoi(argv[16]) : 0;
    const int draws_each = three && argc > 17 ? atoi(argv[17]) : 0;
    const BOOL rounded = argc > 18 && atoi(argv[18]);
    const BOOL small = argc > 19 && atoi(argv[19]);
    const int timed = argc > 20 ? MAX(atoi(argv[20]), 0) : 0;
    if (small && (!noseed || !read0 || cells <= 0 || width / cells < 8 || height / cells < 8))
      return fail("SMALL requires NOSEED, READ0 and cells at least 8x8", nil);
    if (rounded && (three || overlap || blended)) return fail("ROUNDED takes one attachment, no overlap or blend", nil);
    const BOOL half = format == MTLPixelFormatRGBA16Float;
    if (!half && format != MTLPixelFormatBGRA8Unorm) return fail("formats 115 and 80 only", nil);
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) return fail("no Metal device", nil);
    unsigned long size = 0;
    const uint8_t* lib = getsectiondata(&_mh_execute_header, "__DATA", "__metallib", &size);
    NSError* error = nil;
    id<MTLLibrary> library = lib && size
        ? [device newLibraryWithData:dispatch_data_create(lib, size, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT) error:&error]
        : nil;
    if (!library) return fail("no library", error);
    id<MTLRenderPipelineState> (^pipeline)(NSString*) = ^id<MTLRenderPipelineState>(NSString* fragment) {
      MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
      const BOOL twice = overlap && ([fragment hasPrefix:@"fetch"] || (read0 && [fragment hasPrefix:@"carry"]));
      const BOOL tiled = tiles && [fragment hasPrefix:@"carry"];
      d.vertexFunction = [library newFunctionWithName:tiled ? @"tiles_vertex"
                                                      : twice ? @"whole_vertex_twice" : @"whole_vertex"];
      d.fragmentFunction = [library newFunctionWithName:fragment];
      d.colorAttachments[0].pixelFormat = format;
      if (three) {
        d.colorAttachments[1].pixelFormat = MTLPixelFormatRGBA16Float;
        if (!short_pass) d.colorAttachments[2].pixelFormat = MTLPixelFormatR32Float;
      }
      const BOOL reading = [fragment hasPrefix:@"fetch"] || [fragment hasPrefix:@"carry"];
      for (int i = 0; blended && reading && i < (three ? 2 : 1); ++i) {
        d.colorAttachments[i].blendingEnabled = YES;
        d.colorAttachments[i].rgbBlendOperation = MTLBlendOperationAdd;
        d.colorAttachments[i].alphaBlendOperation = MTLBlendOperationAdd;
        d.colorAttachments[i].sourceRGBBlendFactor = MTLBlendFactorOne;
        d.colorAttachments[i].sourceAlphaBlendFactor = MTLBlendFactorOne;
        d.colorAttachments[i].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        d.colorAttachments[i].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
      }
      NSError* e = nil;
      id<MTLRenderPipelineState> p = [device newRenderPipelineStateWithDescriptor:d error:&e];
      if (!p) fail("no render pipeline", e);
      return p;
    };
    id<MTLRenderPipelineState> fill = pipeline(three ? @"seed_three" : @"tri_fragment_buffer");
    id<MTLRenderPipelineState> fetch =
        pipeline(three ? (short_pass ? @"carry_three_short" : read0 ? @"carry_three_read0" : @"carry_three")
                       : rounded ? @"fetch_rounded" : @"fetch_fragment");
    id<MTLRenderPipelineState> only0 = mixed ? pipeline(@"tri_fragment_buffer") : nil;
    if (!fill || !fetch || (mixed && !only0)) return 1;

    MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:width height:height mipmapped:NO];
    td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
    td.storageMode = MTLStorageModePrivate;
    id<MTLTexture> target = nil;
    if (over_surface) {
      if (half) return fail("a surface's texture is format 80", nil);
      NSDictionary* props = @{
        (id)kIOSurfaceWidth : @(width),
        (id)kIOSurfaceHeight : @(height),
        (id)kIOSurfaceBytesPerElement : @4,
        (id)kIOSurfacePixelFormat : @((uint32_t)'BGRA'),
      };
      IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)props);
      if (!surface) return fail("no IOSurface", nil);
      target = [device newTextureWithDescriptor:td iosurface:surface plane:0];
    } else if (heaped) {
      MTLSizeAndAlign sa = [device heapTextureSizeAndAlignWithDescriptor:td];
      MTLHeapDescriptor* hd = [MTLHeapDescriptor new];
      hd.storageMode = MTLStorageModePrivate;
      hd.size = sa.size * 2;
      id<MTLHeap> heap = [device newHeapWithDescriptor:hd];
      target = [heap newTextureWithDescriptor:td];
    } else {
      target = [device newTextureWithDescriptor:td];
    }
    td.usage = MTLTextureUsageShaderRead;
    td.storageMode = MTLStorageModeShared;
    id<MTLTexture> copy = [device newTextureWithDescriptor:td];
    if (!target || !copy) return fail("no texture", nil);
    id<MTLTexture> scratch[2] = {nil, nil};
    if (three) {
      const MTLPixelFormat formats[2] = {MTLPixelFormatRGBA16Float, MTLPixelFormatR32Float};
      for (int i = 0; i < 2; ++i) {
        MTLTextureDescriptor* sd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:formats[i]
                                                                                      width:width
                                                                                     height:height
                                                                                  mipmapped:NO];
        sd.usage = MTLTextureUsageRenderTarget;
        sd.storageMode = plain ? MTLStorageModePrivate : MTLStorageModeMemoryless;
        scratch[i] = [device newTextureWithDescriptor:sd];
        if (!scratch[i]) return fail("no memoryless texture", nil);
      }
    }
    const NSUInteger texel = half ? 8 : 4;
    uint8_t* pixels = malloc(width * height * texel);
    id<MTLBuffer> colours = [device newBufferWithLength:16 * cells * cells options:MTLResourceStorageModeShared];
    float* colour = colours.contents;
    if (three) memset(colour, 0, 16 * cells * cells);
    for (int i = 0; !three && i < cells * cells; ++i) {
      colour[i * 4] = 0.25f;
      colour[i * 4 + 1] = (float)(i % 4) * 0.25f;
      colour[i * 4 + 2] = (float)(i / 4 % 4) * 0.25f;
      colour[i * 4 + 3] = 1;
    }
    id<MTLCommandQueue> queue = [device newCommandQueue];
    printf("metalfetch: %lux%lu, format %lu, %dx%d cells%s%s%s%s%s%s%s%s\n", (unsigned long)width,
           (unsigned long)height, (unsigned long)format, cells, cells,
           over_surface ? ", over a surface" : heaped ? ", in a heap" : "",
           three ? (short_pass ? ", three colours, two attached" : ", three attachments") : "",
           overlap ? ", overlapping triangles in one draw" : "",
           plain ? ", private scratch" : "", mixed ? ", mixed with colour-0 draws" : "",
           noseed ? ", nothing written first" : "", blended ? ", the reading draws blend" : "",
           read0 ? (tiles ? ", colour 0 read and loaded, in small tiles" : ", colour 0 read and loaded") : "");
    if (small) puts("metalfetch: small scissor");
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    double* gpu = calloc(timed + 1, sizeof *gpu);
    double* wall = calloc(timed + 1, sizeof *wall);
    int gpu_count = 0, wall_count = 0;
    int bad_total = 0;
    for (int round = 0; round < rounds + timed; ++round) {
      id<MTLCommandBuffer> cb = [queue commandBuffer];
      MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
      rp.colorAttachments[0].texture = target;
      rp.colorAttachments[0].loadAction = read0 && round > 0 ? MTLLoadActionLoad : MTLLoadActionClear;
      rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
      rp.colorAttachments[0].storeAction = MTLStoreActionStore;
      for (int i = 0; three && i < (short_pass ? 1 : 2); ++i) {
        rp.colorAttachments[i + 1].texture = scratch[i];
        rp.colorAttachments[i + 1].loadAction = MTLLoadActionDontCare;
        rp.colorAttachments[i + 1].storeAction = MTLStoreActionDontCare;
      }
      id<MTLRenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:rp];
      if (three && !noseed) {
        [re setRenderPipelineState:fill];
        [re setFragmentBuffer:colours offset:0 atIndex:0];
        [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
      }
      const NSUInteger cw = width / cells, ch = height / cells;
      const NSUInteger sw = small ? cw / 8 : cw - cw / 4, sh = small ? ch / 8 : ch - ch / 4;
      for (int i = 0; i < cells * cells; ++i) {
        MTLScissorRect r = {(i % cells) * cw + cw / 8, (i / cells) * ch + ch / 8, sw, sh};
        [re setScissorRect:r];
        if (three) {
          for (int d = 0; d < (draws_each ? draws_each : 1 + i % 3); ++d) {
            if (mixed) {
              [re setRenderPipelineState:only0];
              [re setFragmentBuffer:colours offset:16 * i atIndex:0];
              [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            }
            [re setRenderPipelineState:fetch];
            if (tiles) {
              const uint32_t grid[2] = {(uint32_t)(width / 8), (uint32_t)(height / 8)};
              [re setVertexBytes:grid length:sizeof grid atIndex:1];
              [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 * grid[0] * grid[1] * tiles];
              continue;
            }
            [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:read0 && overlap ? 6 : 3];
          }
          continue;
        }
        [re setRenderPipelineState:fill];
        [re setFragmentBuffer:colours offset:16 * i atIndex:0];
        [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [re setRenderPipelineState:fetch];
        if (rounded) {
          const float rect[4] = {(float)r.x, (float)r.y, (float)r.width, (float)r.height};
          [re setFragmentBytes:rect length:sizeof rect atIndex:1];
        }
        [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:overlap ? 6 : 3];
      }
      [re endEncoding];
      if (round >= rounds) {
        const uint64_t t0 = mach_absolute_time();
        [cb commit];
        [cb waitUntilCompleted];
        const uint64_t t1 = mach_absolute_time();
        if (cb.status != MTLCommandBufferStatusCompleted) return fail("a timed command buffer failed", cb.error);
        if (round < rounds + timed / 2) continue;
        wall[wall_count++] = (double)(t1 - t0) * tb.numer / tb.denom / 1e6;
        if (cb.GPUStartTime > 0 && cb.GPUEndTime > cb.GPUStartTime)
          gpu[gpu_count++] = (cb.GPUEndTime - cb.GPUStartTime) * 1000;
        continue;
      }
      id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
      [be copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
               sourceSize:MTLSizeMake(width, height, 1) toTexture:copy destinationSlice:0 destinationLevel:0
        destinationOrigin:MTLOriginMake(0, 0, 0)];
      [be endEncoding];
      [cb commit];
      [cb waitUntilCompleted];
      if (cb.status != MTLCommandBufferStatusCompleted) return fail("the command buffer failed", cb.error);
      [copy getBytes:pixels bytesPerRow:width * texel fromRegion:MTLRegionMake2D(0, 0, width, height) mipmapLevel:0];
      int bad = 0, bad_inside = 0;
      for (NSUInteger y = 0; y < height; ++y) {
        for (NSUInteger x = 0; x < width; ++x) {
          const NSUInteger cx = x / cw, cy = y / ch;
          if (cx >= (NSUInteger)cells || cy >= (NSUInteger)cells) continue;
          const NSUInteger ix = x - cx * cw, iy = y - cy * ch;
          const BOOL inside = ix >= cw / 8 && ix < cw / 8 + sw && iy >= ch / 8 && iy < ch / 8 + sh;
          const int i = (int)(cy * cells + cx);
          const int draws = draws_each ? draws_each : 1 + i % 3;
          const float red = overlap ? 0.75f : 0.5f;
          float want[4] = {inside ? red : 0, inside ? colour[i * 4 + 1] : 0, inside ? colour[i * 4 + 2] : 0, 1};
          if (rounded && inside) {
            const float rw = cw - cw / 4, rh = ch - ch / 4;
            const float radius = fminf(rw, rh) * 0.25f;
            const float qx = fabsf((float)ix + 0.5f - (cw / 8 + rw * 0.5f)) - (rw * 0.5f - radius);
            const float qy = fabsf((float)iy + 0.5f - (ch / 8 + rh * 0.5f)) - (rh * 0.5f - radius);
            const float dx = fmaxf(qx, 0), dy = fmaxf(qy, 0);
            const float distance = sqrtf(dx * dx + dy * dy) + fminf(fmaxf(qx, qy), 0) - radius;
            const float alpha = fminf(fmaxf(0.5f - distance, 0), 1) * 0.5f;
            const float ink[3] = {0.25f, 0.5f, 0.75f};
            for (int c = 0; c < 3; ++c) want[c] = ink[c] * alpha + colour[i * 4 + c] * (1 - alpha);
          }
          if (three) {
            want[0] = inside ? draws * 0.125f : 0;
            want[1] = 0;
            want[2] = short_pass ? -1 : inside ? draws * 0.25f : 0;
            if (mixed) want[0] = inside ? draws * 0.125f : 0;
            if (read0) {
              const float steps = draws * (tiles ? tiles : overlap ? 2 : 1);
              want[0] = inside ? (round + 1) * steps / 64.0f : 0;
              want[1] = inside ? fminf(1, steps * 0.125f) : 0;
              want[2] = inside ? fminf(1, steps * 0.25f) : 0;
            }
          }
          float got[4];
          const uint8_t* p = pixels + (y * width + x) * texel;
          if (half) {
            for (int c = 0; c < 4; ++c) {
              uint16_t h;
              memcpy(&h, p + c * 2, 2);
              _Float16 f;
              memcpy(&f, &h, 2);
              got[c] = (float)f;
            }
          } else {
            got[0] = p[2] / 255.0f, got[1] = p[1] / 255.0f, got[2] = p[0] / 255.0f, got[3] = p[3] / 255.0f;
          }
          BOOL wrong = NO;
          for (int c = 0; c < 4; ++c)
            wrong |= want[c] >= 0 && !(got[c] > want[c] - 0.01f && got[c] < want[c] + 0.01f);
          if (!wrong) continue;
          if (inside) ++bad_inside;
          if (bad++ < 4)
            printf("metalfetch: round %d: pixel (%lu, %lu), %s cell %d: %.3f %.3f %.3f %.3f, expected %.3f %.3f %.3f %.3f\n",
                   round, (unsigned long)x, (unsigned long)y, inside ? "inside" : "beside", i, got[0], got[1], got[2],
                   got[3], want[0], want[1], want[2], want[3]);
        }
      }
      printf("metalfetch: round %d: %d of %lu pixels wrong (%d inside a cell's rectangle)\n", round, bad,
             (unsigned long)(width * height), bad_inside);
      bad_total += bad;
    }
    free(pixels);
    if (gpu_count) print_times("the GPU's time for the pass", gpu, gpu_count);
    else if (timed) printf("metalfetch: the GPU's time for the pass: none given (command buffers run untimed)\n");
    if (wall_count) print_times("commit to completion", wall, wall_count);
    free(gpu);
    free(wall);
    if (bad_total) return 1;
    printf("done\n");
    return 0;
  }
}
