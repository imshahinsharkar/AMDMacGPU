/*
 * Copyright (c) 2026 Shahin Sharkar
 * SPDX-License-Identifier: MIT
 *
 * Objective-C Metal driver bundle classes for /Library/GPUBundles/AMDMacGPUMetal.bundle.
 */

#ifndef AMDMACGPU_MTL_DEVICE_H
#define AMDMACGPU_MTL_DEVICE_H

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

NS_ASSUME_NONNULL_BEGIN

@class AMDMacGPUMTLDevice;
@class AMDMacGPUMTLBuffer;
@class AMDMacGPUMTLCommandQueue;
@class AMDMacGPUMTLCommandBuffer;
@class AMDMacGPUMTLLibrary;
@class AMDMacGPUMTLFunction;
@class AMDMacGPUMTLComputePipelineState;
@class AMDMacGPUMTLComputeCommandEncoder;

@interface AMDMacGPUMTLDevice : NSObject

@property (nonatomic, readonly, copy) NSString *name;
@property (nonatomic, readonly) uint64_t registryID;
@property (nonatomic, readonly) uint64_t recommendedMaxWorkingSetSize;
@property (nonatomic, readonly) NSUInteger maxBufferLength;
@property (nonatomic, readonly) uint32_t runtimeFlags;
@property (nonatomic, readonly, getter=isLowPower) BOOL lowPower;
@property (nonatomic, readonly, getter=isHeadless) BOOL headless;
@property (nonatomic, readonly, getter=isRemovable) BOOL removable;
@property (nonatomic, readonly) BOOL hasUnifiedMemory;

+ (nullable instancetype)createDefaultDevice;
- (nullable instancetype)initWithDefaultTransport;

- (nullable AMDMacGPUMTLBuffer *)newBufferWithLength:(NSUInteger)length
                                             options:(MTLResourceOptions)options;
- (nullable AMDMacGPUMTLBuffer *)newBufferWithBytes:(const void *)pointer
                                             length:(NSUInteger)length
                                            options:(MTLResourceOptions)options;
- (nullable AMDMacGPUMTLCommandQueue *)newCommandQueue;
- (nullable AMDMacGPUMTLLibrary *)newLibraryWithData:(dispatch_data_t)data
                                               error:(NSError * _Nullable * _Nullable)error;
- (nullable AMDMacGPUMTLComputePipelineState *)
    newComputePipelineStateWithFunction:(AMDMacGPUMTLFunction *)computeFunction
                                  error:(NSError * _Nullable * _Nullable)error;

@end

@interface AMDMacGPUMTLBuffer : NSObject

@property (nonatomic, readonly) AMDMacGPUMTLDevice *device;
@property (nonatomic, readonly) NSUInteger length;
@property (nonatomic, readonly) uint64_t gpuAddress;
@property (nonatomic, copy, nullable) NSString *label;

- (nullable void *)contents;
- (void)didModifyRange:(NSRange)range;

@end

@interface AMDMacGPUMTLCommandQueue : NSObject

@property (nonatomic, readonly) AMDMacGPUMTLDevice *device;
@property (nonatomic, copy, nullable) NSString *label;

- (nullable AMDMacGPUMTLCommandBuffer *)commandBuffer;
- (nullable AMDMacGPUMTLCommandBuffer *)commandBufferWithUnretainedReferences;

@end

@interface AMDMacGPUMTLCommandBuffer : NSObject

@property (nonatomic, readonly) AMDMacGPUMTLCommandQueue *commandQueue;
@property (nonatomic, readonly) AMDMacGPUMTLDevice *device;
@property (nonatomic, readonly) MTLCommandBufferStatus status;
@property (nonatomic, readonly, nullable) NSError *error;
@property (nonatomic, readonly) uint64_t submittedFenceSeq;
@property (nonatomic, readonly) uint32_t dispatchCount;
@property (nonatomic, readonly) uint32_t executionBackendFlags;
@property (nonatomic, copy, nullable) NSString *label;

- (nullable AMDMacGPUMTLComputeCommandEncoder *)computeCommandEncoder;
- (void)enqueue;
- (void)commit;
- (void)waitUntilScheduled;
- (void)waitUntilCompleted;

@end

@interface AMDMacGPUMTLLibrary : NSObject

@property (nonatomic, readonly) AMDMacGPUMTLDevice *device;
@property (nonatomic, readonly, copy) NSArray<NSString *> *functionNames;
@property (nonatomic, copy, nullable) NSString *label;

- (nullable AMDMacGPUMTLFunction *)newFunctionWithName:(NSString *)functionName;

@end

@interface AMDMacGPUMTLFunction : NSObject

@property (nonatomic, readonly) AMDMacGPUMTLDevice *device;
@property (nonatomic, readonly, copy) NSString *name;
@property (nonatomic, readonly) MTLFunctionType functionType;
@property (nonatomic, copy, nullable) NSString *label;

@end

@interface AMDMacGPUMTLComputePipelineState : NSObject

@property (nonatomic, readonly) AMDMacGPUMTLDevice *device;
@property (nonatomic, readonly) NSUInteger maxTotalThreadsPerThreadgroup;
@property (nonatomic, readonly) NSUInteger threadExecutionWidth;
@property (nonatomic, readonly) NSUInteger staticThreadgroupMemoryLength;
@property (nonatomic, readonly) uint32_t pipelineFlags;
@property (nonatomic, readonly) uint32_t spirvWordCount;
@property (nonatomic, copy, nullable) NSString *label;

@end

@interface AMDMacGPUMTLComputeCommandEncoder : NSObject

@property (nonatomic, readonly) AMDMacGPUMTLDevice *device;
@property (nonatomic, copy, nullable) NSString *label;

- (void)setComputePipelineState:(AMDMacGPUMTLComputePipelineState *)state;
- (void)setBuffer:(nullable AMDMacGPUMTLBuffer *)buffer
           offset:(NSUInteger)offset
          atIndex:(NSUInteger)index;
- (void)setBytes:(const void *)bytes
          length:(NSUInteger)length
         atIndex:(NSUInteger)index;
- (void)setThreadgroupMemoryLength:(NSUInteger)length
                           atIndex:(NSUInteger)index;
- (void)dispatchThreadgroups:(MTLSize)threadgroupsPerGrid
       threadsPerThreadgroup:(MTLSize)threadsPerThreadgroup;
- (void)dispatchThreads:(MTLSize)threadsPerGrid
  threadsPerThreadgroup:(MTLSize)threadsPerThreadgroup;
- (void)endEncoding;

@end

/* C entry point exported by the bundle for Metal / interposer factories */
id<MTLDevice> _Nullable AMDMacGPUCreateSystemDefaultDevice(void) NS_RETURNS_RETAINED;

NS_ASSUME_NONNULL_END

#endif /* AMDMACGPU_MTL_DEVICE_H */