// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import "vphoned_ax_hierarchy.h"
typedef struct {
 VPAxFunctions ax;
 int (*perform)(CFTypeRef,CFStringRef);
 int (*setValue)(CFTypeRef,CFStringRef,CFTypeRef);
} VPAxElementFunctions;
NSDictionary *vp_ax_element_run(VPAxElementFunctions functions, CFTypeRef root, pid_t pid, NSDictionary *selector, NSDictionary *operation, BOOL switchesEnabled);
NSDictionary *vp_ax_element(int pid, NSDictionary *selector, NSDictionary *operation);
