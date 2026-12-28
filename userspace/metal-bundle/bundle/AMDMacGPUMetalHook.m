/*
 * Copyright (c) 2026 Shahin Sharkar
 * SPDX-License-Identifier: MIT
 *
 * Opt-in DYLD_INSERT_LIBRARIES interposer hooking MTLCreateSystemDefaultDevice
 * and MTLCopyAllDevices into AMDMacGPUMTLDevice when AMDMACGPU_MTL_INTERPOSE=1.
 */

#import "AMDMacGPUMTLDevice.h"
#include <stdlib.h>
#include <string.h>

static BOOL amdmacgpu_interpose_enabled(void) {
    const char *env = getenv("AMDMACGPU_MTL_INTERPOSE");
    return env && (strcmp(env, "1") == 0 || strcasecmp(env, "true") == 0);
}

static id<MTLDevice> amdmacgpu_interposed_MTLCreateSystemDefaultDevice(void) NS_RETURNS_RETAINED;
static NSArray<id<MTLDevice>> *amdmacgpu_interposed_MTLCopyAllDevices(void) NS_RETURNS_RETAINED;

static id<MTLDevice> amdmacgpu_interposed_MTLCreateSystemDefaultDevice(void) {
    if (amdmacgpu_interpose_enabled()) {
        id<MTLDevice> custom = AMDMacGPUCreateSystemDefaultDevice();
        if (custom) {
            return custom;
        }
    }
    return MTLCreateSystemDefaultDevice();
}

static NSArray<id<MTLDevice>> *amdmacgpu_interposed_MTLCopyAllDevices(void) {
    NSArray<id<MTLDevice>> *orig = MTLCopyAllDevices();
    if (!amdmacgpu_interpose_enabled()) {
        return orig;
    }

    id<MTLDevice> custom = AMDMacGPUCreateSystemDefaultDevice();
    if (!custom) {
        return orig;
    }

    NSMutableArray<id<MTLDevice>> *combined = [NSMutableArray arrayWithObject:custom];
    if (orig) {
        [combined addObjectsFromArray:orig];
    }
    return [combined copy];
}

struct amdmacgpu_dyld_interpose {
    const void *replacement;
    const void *replacee;
};

__attribute__((used, section("__DATA,__interpose")))
static const struct amdmacgpu_dyld_interpose kAMDMacGPUMetalInterpose[] = {
    { (const void *)amdmacgpu_interposed_MTLCreateSystemDefaultDevice,
      (const void *)MTLCreateSystemDefaultDevice },
    { (const void *)amdmacgpu_interposed_MTLCopyAllDevices,
      (const void *)MTLCopyAllDevices },
};
