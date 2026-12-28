/*
 * Copyright (c) 2026 Shahin Sharkar
 * SPDX-License-Identifier: MIT
 */

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import "../userspace/metal-bundle/bundle/AMDMacGPUMTLDevice.h"
#include "../userspace/metal-bundle/include/amdmacgpu_metal_bridge.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        assert(sizeof(struct amdmacgpu_mtl_device_info) == 48);

        if (argc < 2) {
            fprintf(stderr, "Usage: %s <path/to/AMDMacGPUMetal.bundle>\n", argv[0]);
            return 2;
        }

        setenv("AMDMACGPU_DARWIN_MOCK", "1", 1);

        NSString *bundlePath = [NSString stringWithUTF8String:argv[1]];
        NSBundle *bundle = [NSBundle bundleWithPath:bundlePath];
        assert(bundle != nil);

        NSError *loadErr = nil;
        BOOL loaded = [bundle loadAndReturnError:&loadErr];
        if (!loaded) {
            fprintf(stderr, "Failed to load bundle %s: %s\n",
                    argv[1], loadErr.localizedDescription.UTF8String);
            return 1;
        }

        Class principal = [bundle principalClass];
        assert(principal != Nil);
        assert([NSStringFromClass(principal) isEqualToString:@"AMDMacGPUMTLDevice"]);

        // 1. Instantiate device via principalClass factory
        id devObj = [(id)principal performSelector:@selector(createDefaultDevice)];
        assert(devObj != nil);
        assert([devObj conformsToProtocol:@protocol(MTLDevice)]);

        AMDMacGPUMTLDevice *dev = (AMDMacGPUMTLDevice *)devObj;
        assert([dev.name containsString:@"AMDMacGPU"]);
        assert([dev.name containsString:@"0x747e"]);
        assert(dev.registryID == 0x100200000000747EULL);
        assert(dev.recommendedMaxWorkingSetSize > 0);
        assert(dev.maxBufferLength > 0);
        assert((dev.runtimeFlags & AMDMACGPU_MTL_RUNTIME_FLAG_MOCK_BACKEND) != 0);
        assert(dev.hasUnifiedMemory == NO);
        assert(dev.isHeadless == NO);

        // 2. Buffer allocation, initial bytes copy, CPU readback & GPU address
        const uint32_t sample[4] = { 0xCAFEBABEu, 0x12345678u, 0xA5A55A5Au, 0x00FF00FFu };
        AMDMacGPUMTLBuffer *buf = [dev newBufferWithBytes:sample
                                                   length:sizeof(sample)
                                                  options:MTLResourceStorageModeShared];
        assert(buf != nil);
        assert([buf conformsToProtocol:@protocol(MTLBuffer)]);
        assert(buf.length == sizeof(sample));
        assert(buf.gpuAddress != 0);
        assert(buf.contents != NULL);
        assert(memcmp(buf.contents, sample, sizeof(sample)) == 0);

        // 3. Command queue + command buffer commit & waitUntilCompleted
        AMDMacGPUMTLCommandQueue *queue = [dev newCommandQueue];
        assert(queue != nil);
        assert([queue conformsToProtocol:@protocol(MTLCommandQueue)]);

        AMDMacGPUMTLCommandBuffer *cmd = [queue commandBuffer];
        assert(cmd != nil);
        assert([cmd conformsToProtocol:@protocol(MTLCommandBuffer)]);
        assert(cmd.status == MTLCommandBufferStatusNotEnqueued);

        [cmd enqueue];
        assert(cmd.status == MTLCommandBufferStatusEnqueued);

        [cmd commit];
        assert(cmd.status == MTLCommandBufferStatusCommitted);
        assert(cmd.submittedFenceSeq >= 1);

        [cmd waitUntilCompleted];
        assert(cmd.status == MTLCommandBufferStatusCompleted);
        assert(cmd.error == nil);

        // 4. Library container validation (synthetic MTLB header vs invalid data)
        const uint8_t validHeader[16] = { 'M', 'T', 'L', 'B', 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        dispatch_data_t goodData = dispatch_data_create(
            validHeader, sizeof(validHeader), NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        NSError *libErr = nil;
        AMDMacGPUMTLLibrary *lib = [dev newLibraryWithData:goodData error:&libErr];
        assert(lib != nil && libErr == nil);
        assert([lib conformsToProtocol:@protocol(MTLLibrary)]);

        const uint8_t badBytes[8] = { 'B', 'A', 'D', '!', 0, 0, 0, 0 };
        dispatch_data_t badData = dispatch_data_create(
            badBytes, sizeof(badBytes), NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        NSError *badErr = nil;
        AMDMacGPUMTLLibrary *badLib = [dev newLibraryWithData:badData error:&badErr];
        assert(badLib == nil && badErr != nil);

        printf("metal_bundle_objc_test: loaded %s (%s) — all assertions passed.\n",
               argv[1], dev.name.UTF8String);
        return 0;
    }
}
