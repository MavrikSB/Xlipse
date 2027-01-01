// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <Foundation/Foundation.h>
typedef void *(*VPAxSymbolResolver)(const char *name);
NSDictionary *vp_ax_settings_get_with(VPAxSymbolResolver resolve, NSString *feature);
NSDictionary *vp_ax_settings_set_with(VPAxSymbolResolver resolve, NSString *feature, id value);
NSDictionary *vp_ax_settings_get(NSString *feature);
NSDictionary *vp_ax_settings_set(NSString *feature, id value);
