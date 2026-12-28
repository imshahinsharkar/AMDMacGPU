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
        assert(sizeof(struct amdmacgpu_mtl_compute_pipeline_info) == 24);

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
        AMDMacGPUMTLDevice *dev = [(Class)principal createDefaultDevice];
        assert(dev != nil);
        assert([dev conformsToProtocol:@protocol(MTLDevice)]);
        assert([dev.name containsString:@"AMDMacGPU"]);
        assert([dev.name containsString:@"0x747e"]);
        assert(dev.registryID == 0x100200000000747EULL);
        assert(dev.recommendedMaxWorkingSetSize > 0);
        assert(dev.maxBufferLength > 0);
        assert((dev.runtimeFlags & AMDMACGPU_MTL_RUNTIME_FLAG_MOCK_BACKEND) != 0);
        assert(dev.hasUnifiedMemory == NO);
        assert(dev.isHeadless == NO);

        // 2. Buffer allocation, initial bytes copy, CPU readback & GPU address
        const float inputA[4] = { 1.0f, 2.0f, 3.0f, 4.0f };
        const float inputB[4] = { 10.0f, 20.0f, 30.0f, 40.0f };
        AMDMacGPUMTLBuffer *bufA = [dev newBufferWithBytes:inputA
                                                    length:sizeof(inputA)
                                                   options:MTLResourceStorageModeShared];
        AMDMacGPUMTLBuffer *bufB = [dev newBufferWithBytes:inputB
                                                    length:sizeof(inputB)
                                                   options:MTLResourceStorageModeShared];
        AMDMacGPUMTLBuffer *bufOut = [dev newBufferWithLength:sizeof(inputA)
                                                      options:MTLResourceStorageModeShared];
        assert(bufA != nil && bufB != nil && bufOut != nil);
        assert([bufA conformsToProtocol:@protocol(MTLBuffer)]);
        assert(bufA.length == sizeof(inputA));
        assert(bufA.gpuAddress != 0 && bufOut.gpuAddress != 0);
        assert(bufA.contents != NULL && memcmp(bufA.contents, inputA, sizeof(inputA)) == 0);

        // 3. Library -> Function -> ComputePipelineState
        const uint8_t validHeader[16] = { 'M', 'T', 'L', 'B', 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        dispatch_data_t goodData = dispatch_data_create(
            validHeader, sizeof(validHeader), NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        NSError *libErr = nil;
        AMDMacGPUMTLLibrary *lib = [dev newLibraryWithData:goodData error:&libErr];
        assert(lib != nil && libErr == nil);
        assert([lib conformsToProtocol:@protocol(MTLLibrary)]);

        AMDMacGPUMTLFunction *fn = [lib newFunctionWithName:@"vector_add_f32"];
        assert(fn != nil);
        assert([fn conformsToProtocol:@protocol(MTLFunction)]);
        assert([fn.name isEqualToString:@"vector_add_f32"]);
        assert(fn.functionType == MTLFunctionTypeKernel);

        NSError *psoErr = nil;
        AMDMacGPUMTLComputePipelineState *pso =
            [dev newComputePipelineStateWithFunction:fn error:&psoErr];
        assert(pso != nil && psoErr == nil);
        assert([pso conformsToProtocol:@protocol(MTLComputePipelineState)]);
        assert(pso.maxTotalThreadsPerThreadgroup == 1024);
        assert(pso.threadExecutionWidth == 32);

        // Invalid library bytes must still be rejected cleanly
        const uint8_t badBytes[8] = { 'B', 'A', 'D', '!', 0, 0, 0, 0 };
        dispatch_data_t badData = dispatch_data_create(
            badBytes, sizeof(badBytes), NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        NSError *badErr = nil;
        AMDMacGPUMTLLibrary *badLib = [dev newLibraryWithData:badData error:&badErr];
        assert(badLib == nil && badErr != nil);

        // 4. CommandQueue -> CommandBuffer -> ComputeCommandEncoder -> Commit & Wait
        AMDMacGPUMTLCommandQueue *queue = [dev newCommandQueue];
        assert(queue != nil);
        assert([queue conformsToProtocol:@protocol(MTLCommandQueue)]);

        AMDMacGPUMTLCommandBuffer *cmd = [queue commandBuffer];
        assert(cmd != nil);
        assert([cmd conformsToProtocol:@protocol(MTLCommandBuffer)]);
        assert(cmd.status == MTLCommandBufferStatusNotEnqueued);

        AMDMacGPUMTLComputeCommandEncoder *enc = [cmd computeCommandEncoder];
        assert(enc != nil);
        assert([enc conformsToProtocol:@protocol(MTLComputeCommandEncoder)]);
        assert([enc conformsToProtocol:@protocol(MTLCommandEncoder)]);

        struct { uint32_t count; float scale; } params = { 4u, 2.0f };
        [enc setComputePipelineState:pso];
        [enc setBuffer:bufA offset:0 atIndex:0];
        [enc setBuffer:bufB offset:0 atIndex:1];
        [enc setBuffer:bufOut offset:0 atIndex:2];
        [enc setBytes:&params length:sizeof(params) atIndex:3];
        [enc setThreadgroupMemoryLength:256 atIndex:0];
        [enc dispatchThreadgroups:MTLSizeMake(1, 1, 1)
            threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
        [enc dispatchThreads:MTLSizeMake(64, 1, 1)
       threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
        [enc endEncoding];

        [cmd enqueue];
        assert(cmd.status == MTLCommandBufferStatusEnqueued);

        [cmd commit];
        assert(cmd.status == MTLCommandBufferStatusCommitted);
        assert(cmd.submittedFenceSeq >= 1);
        assert(cmd.dispatchCount == 2);
        assert((cmd.executionBackendFlags & AMDMACGPU_MTL_CMD_FLAG_PM4_SUBMITTED) != 0);

        [cmd waitUntilCompleted];
        assert(cmd.status == MTLCommandBufferStatusCompleted);
        assert(cmd.error == nil);

        printf("metal_bundle_objc_test: loaded %s (%s, dispatches=%u) — all assertions passed.\n",
               argv[1], dev.name.UTF8String, cmd.dispatchCount);
        return 0;
    }
}