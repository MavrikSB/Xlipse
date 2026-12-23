// SPDX-License-Identifier: GPL-2.0-or-later OR LGPL-3.0-or-later
#ifndef IDROID_RGFX_IOS_PREFIX_H_
#define IDROID_RGFX_IOS_PREFIX_H_

#include <Availability.h>
#include <os/availability.h>

#pragma push_macro("API_UNAVAILABLE")
#pragma push_macro("__API_UNAVAILABLE")
#undef API_UNAVAILABLE
#undef __API_UNAVAILABLE
#define API_UNAVAILABLE(...)
#define __API_UNAVAILABLE(...)
#import <Metal/Metal.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOReturn.h>
#pragma pop_macro("__API_UNAVAILABLE")
#pragma pop_macro("API_UNAVAILABLE")

typedef NS_ENUM(NSUInteger, MTLDeviceLocation) {
	MTLDeviceLocationBuiltIn = 0,
	MTLDeviceLocationSlot = 1,
	MTLDeviceLocationExternal = 2,
	MTLDeviceLocationUnspecified = NSUIntegerMax,
};



#if defined(__IPHONE_OS_VERSION_MAX_ALLOWED) && __IPHONE_OS_VERSION_MAX_ALLOWED < 270000
typedef NSInteger MTLTensorPlaneType;
typedef NSInteger MTLForwardProgressUsage;
@class MTLTensorBufferAttachments;

@interface MTLComputePipelineDescriptor (RgfxIOSSdkCompat)
@property(nonatomic) MTLForwardProgressUsage forwardProgressUsage;
@end

@interface MTLTextureViewDescriptor (RgfxIOSSdkCompat)
@property(nonatomic) float minLOD;
@end
#endif

#endif
