// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <Foundation/Foundation.h>
typedef struct {
 CFTypeRef (*createApp)(pid_t);
 int (*copy)(CFTypeRef,CFStringRef,CFTypeRef *);
 int (*setTimeout)(CFTypeRef,float);
 CFTypeID (*elementTypeID)(void);
 CFTypeID (*valueTypeID)(void);
 Boolean (*getValue)(CFTypeRef,int,void *);
} VPAxFunctions;
NSDictionary *vp_ax_walk(VPAxFunctions functions, CFTypeRef root, pid_t pid, int maxElements, int maxDepth, int timeoutMS);
NSDictionary *vp_ax_walk_with_readiness(VPAxFunctions functions, CFTypeRef root, pid_t pid, int maxElements, int maxDepth, int timeoutMS, BOOL switchesEnabled);
NSDictionary *vp_ax_hierarchy(int pid, int maxElements, int maxDepth, int timeoutMS);
VPAxFunctions vp_ax_load_functions(void);
NSDictionary *vp_ax_with_enabled(void (^body)(BOOL enabledForInvocation));
