/*
 * Copyright (c) 2026 Shahin Sharkar
 * SPDX-License-Identifier: MIT
 */

#import "AMDMacGPUMTLDevice.h"
#include "../include/amdmacgpu_metal_bridge.h"

static NSString *const kAMDMacGPUMetalErrorDomain = @"org.amdmacgpu.MetalBundle";

// ============================================================================
// Private Initializer Categories
// ============================================================================

@interface AMDMacGPUMTLDevice () {
@public
    amdmacgpu_mtl_device_t _runtimeDev;
    struct amdmacgpu_mtl_device_info _info;
    NSString *_deviceName;
}
@end

@interface AMDMacGPUMTLBuffer () {
@public
    AMDMacGPUMTLDevice *_device;
    amdmacgpu_mtl_buffer_t _runtimeBuf;
}
- (nullable instancetype)initWithDevice:(AMDMacGPUMTLDevice *)device
                          runtimeBuffer:(amdmacgpu_mtl_buffer_t)runtimeBuf;
@end

@interface AMDMacGPUMTLCommandQueue () {
@public
    AMDMacGPUMTLDevice *_device;
    amdmacgpu_mtl_command_queue_t _runtimeQueue;
}
- (nullable instancetype)initWithDevice:(AMDMacGPUMTLDevice *)device
                           runtimeQueue:(amdmacgpu_mtl_command_queue_t)runtimeQueue;
@end

@interface AMDMacGPUMTLCommandBuffer () {
@public
    AMDMacGPUMTLCommandQueue *_queue;
    amdmacgpu_mtl_command_buffer_t _runtimeCmd;
    MTLCommandBufferStatus _status;
    NSError *_error;
    uint64_t _fenceSeq;
}
- (nullable instancetype)initWithQueue:(AMDMacGPUMTLCommandQueue *)queue
                      runtimeCmdBuffer:(amdmacgpu_mtl_command_buffer_t)runtimeCmd;
@end

@interface AMDMacGPUMTLLibrary () {
@public
    AMDMacGPUMTLDevice *_device;
    amdmacgpu_mtl_library_t _runtimeLib;
    NSArray<NSString *> *_functionNames;
}
- (nullable instancetype)initWithDevice:(AMDMacGPUMTLDevice *)device
                         runtimeLibrary:(amdmacgpu_mtl_library_t)runtimeLib;
@end

@interface AMDMacGPUMTLFunction () {
@public
    AMDMacGPUMTLLibrary *_library;
    amdmacgpu_mtl_function_t _runtimeFunc;
    NSString *_fnName;
}
- (nullable instancetype)initWithLibrary:(AMDMacGPUMTLLibrary *)library
                         runtimeFunction:(amdmacgpu_mtl_function_t)runtimeFunc;
@end

@interface AMDMacGPUMTLComputePipelineState () {
@public
    AMDMacGPUMTLDevice *_device;
    amdmacgpu_mtl_compute_pipeline_t _runtimePso;
    struct amdmacgpu_mtl_compute_pipeline_info _psoInfo;
}
- (nullable instancetype)initWithDevice:(AMDMacGPUMTLDevice *)device
                        runtimePipeline:(amdmacgpu_mtl_compute_pipeline_t)runtimePso;
@end

@interface AMDMacGPUMTLComputeCommandEncoder () {
    AMDMacGPUMTLCommandBuffer *_cmdBuffer;
    amdmacgpu_mtl_compute_encoder_t _runtimeEnc;
    BOOL _ended;
}
- (nullable instancetype)initWithCommandBuffer:(AMDMacGPUMTLCommandBuffer *)cmdBuffer
                                runtimeEncoder:(amdmacgpu_mtl_compute_encoder_t)runtimeEnc;
@end

// ============================================================================
// AMDMacGPUMTLDevice
// ============================================================================

@implementation AMDMacGPUMTLDevice

+ (nullable instancetype)createDefaultDevice {
    return [[self alloc] initWithDefaultTransport];
}

- (nullable instancetype)initWithDefaultTransport {
    self = [super init];
    if (!self) return nil;

    _runtimeDev = amdmacgpu_mtl_device_create();
    if (!_runtimeDev) {
        return nil;
    }

    if (amdmacgpu_mtl_device_get_info(_runtimeDev, &_info) != 0) {
        amdmacgpu_mtl_device_destroy(_runtimeDev);
        _runtimeDev = NULL;
        return nil;
    }

    const char *cName = amdmacgpu_mtl_device_get_name(_runtimeDev);
    _deviceName = cName ? [NSString stringWithUTF8String:cName] : @"AMDMacGPU Radeon";
    return self;
}

- (void)dealloc {
    if (_runtimeDev) {
        amdmacgpu_mtl_device_destroy(_runtimeDev);
        _runtimeDev = NULL;
    }
}

- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    if (aProtocol == @protocol(MTLDevice)) {
        return YES;
    }
    return [super conformsToProtocol:aProtocol];
}

- (NSString *)name {
    return _deviceName;
}

- (uint64_t)registryID {
    return _info.registry_id;
}

- (uint64_t)recommendedMaxWorkingSetSize {
    return _info.recommended_max_working_set_size;
}

- (NSUInteger)maxBufferLength {
    return (NSUInteger)_info.max_buffer_length;
}

- (uint32_t)runtimeFlags {
    return _info.runtime_flags;
}

- (BOOL)isLowPower {
    return _info.is_low_power != 0;
}

- (BOOL)isHeadless {
    return _info.is_headless != 0;
}

- (BOOL)isRemovable {
    return NO;
}

- (BOOL)hasUnifiedMemory {
    return _info.has_unified_memory != 0;
}

- (nullable AMDMacGPUMTLBuffer *)newBufferWithLength:(NSUInteger)length
                                             options:(MTLResourceOptions)options {
    uint32_t storageMode =
        (uint32_t)((options & MTLResourceStorageModeMask) >> MTLResourceStorageModeShift);
    amdmacgpu_mtl_buffer_t raw =
        amdmacgpu_mtl_buffer_create(_runtimeDev, (uint64_t)length, storageMode, NULL);
    if (!raw) return nil;
    return [[AMDMacGPUMTLBuffer alloc] initWithDevice:self runtimeBuffer:raw];
}

- (nullable AMDMacGPUMTLBuffer *)newBufferWithBytes:(const void *)pointer
                                             length:(NSUInteger)length
                                            options:(MTLResourceOptions)options {
    if (!pointer || length == 0) return nil;
    uint32_t storageMode =
        (uint32_t)((options & MTLResourceStorageModeMask) >> MTLResourceStorageModeShift);
    amdmacgpu_mtl_buffer_t raw =
        amdmacgpu_mtl_buffer_create(_runtimeDev, (uint64_t)length, storageMode, pointer);
    if (!raw) return nil;
    return [[AMDMacGPUMTLBuffer alloc] initWithDevice:self runtimeBuffer:raw];
}

- (nullable AMDMacGPUMTLCommandQueue *)newCommandQueue {
    amdmacgpu_mtl_command_queue_t raw = amdmacgpu_mtl_command_queue_create(_runtimeDev);
    if (!raw) return nil;
    return [[AMDMacGPUMTLCommandQueue alloc] initWithDevice:self runtimeQueue:raw];
}

- (nullable AMDMacGPUMTLLibrary *)newLibraryWithData:(dispatch_data_t)data
                                               error:(NSError * _Nullable * _Nullable)error {
    if (!data) {
        if (error) {
            *error = [NSError errorWithDomain:kAMDMacGPUMetalErrorDomain
                                         code:1
                                     userInfo:@{ NSLocalizedDescriptionKey: @"Empty dispatch_data_t passed to newLibraryWithData" }];
        }
        return nil;
    }

    const void *mapPtr = NULL;
    size_t mapSize = 0;
    dispatch_data_t mapped = dispatch_data_create_map(data, &mapPtr, &mapSize);
    if (!mapped || !mapPtr || mapSize == 0) {
        if (error) {
            *error = [NSError errorWithDomain:kAMDMacGPUMetalErrorDomain
                                         code:2
                                     userInfo:@{ NSLocalizedDescriptionKey: @"Failed to map dispatch_data_t for MTLLibrary" }];
        }
        return nil;
    }

    amdmacgpu_mtl_library_t raw =
        amdmacgpu_mtl_library_create_from_data(_runtimeDev, (const uint8_t *)mapPtr, mapSize);
    (void)mapped;

    if (!raw) {
        if (error) {
            *error = [NSError errorWithDomain:kAMDMacGPUMetalErrorDomain
                                         code:3
                                     userInfo:@{ NSLocalizedDescriptionKey: @"Invalid .metallib / AIR container" }];
        }
        return nil;
    }

    return [[AMDMacGPUMTLLibrary alloc] initWithDevice:self runtimeLibrary:raw];
}

- (nullable AMDMacGPUMTLComputePipelineState *)
    newComputePipelineStateWithFunction:(AMDMacGPUMTLFunction *)computeFunction
                                  error:(NSError * _Nullable * _Nullable)error {
    if (!computeFunction || !computeFunction->_runtimeFunc) {
        if (error) {
            *error = [NSError errorWithDomain:kAMDMacGPUMetalErrorDomain
                                         code:4
                                     userInfo:@{ NSLocalizedDescriptionKey: @"Invalid MTLFunction passed to newComputePipelineStateWithFunction" }];
        }
        return nil;
    }

    amdmacgpu_mtl_compute_pipeline_t raw =
        amdmacgpu_mtl_compute_pipeline_create(_runtimeDev, computeFunction->_runtimeFunc);
    if (!raw) {
        if (error) {
            *error = [NSError errorWithDomain:kAMDMacGPUMetalErrorDomain
                                         code:5
                                     userInfo:@{ NSLocalizedDescriptionKey: @"Failed to compile compute pipeline state via metal2vulkan" }];
        }
        return nil;
    }

    return [[AMDMacGPUMTLComputePipelineState alloc] initWithDevice:self runtimePipeline:raw];
}

@end

// ============================================================================
// AMDMacGPUMTLBuffer
// ============================================================================

@implementation AMDMacGPUMTLBuffer

- (nullable instancetype)initWithDevice:(AMDMacGPUMTLDevice *)device
                          runtimeBuffer:(amdmacgpu_mtl_buffer_t)runtimeBuf {
    self = [super init];
    if (!self) {
        amdmacgpu_mtl_buffer_destroy(runtimeBuf);
        return nil;
    }
    _device = device;
    _runtimeBuf = runtimeBuf;
    return self;
}

- (void)dealloc {
    if (_runtimeBuf) {
        amdmacgpu_mtl_buffer_destroy(_runtimeBuf);
        _runtimeBuf = NULL;
    }
}

- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    if (aProtocol == @protocol(MTLBuffer) || aProtocol == @protocol(MTLResource)) {
        return YES;
    }
    return [super conformsToProtocol:aProtocol];
}

- (AMDMacGPUMTLDevice *)device {
    return _device;
}

- (NSUInteger)length {
    return (NSUInteger)amdmacgpu_mtl_buffer_length(_runtimeBuf);
}

- (uint64_t)gpuAddress {
    return amdmacgpu_mtl_buffer_gpu_address(_runtimeBuf);
}

- (nullable void *)contents {
    return amdmacgpu_mtl_buffer_contents(_runtimeBuf);
}

- (void)didModifyRange:(NSRange)range {
    (void)range;
}

@end

// ============================================================================
// AMDMacGPUMTLCommandQueue
// ============================================================================

@implementation AMDMacGPUMTLCommandQueue

- (nullable instancetype)initWithDevice:(AMDMacGPUMTLDevice *)device
                           runtimeQueue:(amdmacgpu_mtl_command_queue_t)runtimeQueue {
    self = [super init];
    if (!self) {
        amdmacgpu_mtl_command_queue_destroy(runtimeQueue);
        return nil;
    }
    _device = device;
    _runtimeQueue = runtimeQueue;
    return self;
}

- (void)dealloc {
    if (_runtimeQueue) {
        amdmacgpu_mtl_command_queue_destroy(_runtimeQueue);
        _runtimeQueue = NULL;
    }
}

- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    if (aProtocol == @protocol(MTLCommandQueue)) {
        return YES;
    }
    return [super conformsToProtocol:aProtocol];
}

- (AMDMacGPUMTLDevice *)device {
    return _device;
}

- (nullable AMDMacGPUMTLCommandBuffer *)commandBuffer {
    amdmacgpu_mtl_command_buffer_t raw = amdmacgpu_mtl_command_buffer_create(_runtimeQueue);
    if (!raw) return nil;
    return [[AMDMacGPUMTLCommandBuffer alloc] initWithQueue:self runtimeCmdBuffer:raw];
}

- (nullable AMDMacGPUMTLCommandBuffer *)commandBufferWithUnretainedReferences {
    return [self commandBuffer];
}

@end

// ============================================================================
// AMDMacGPUMTLCommandBuffer
// ============================================================================

@implementation AMDMacGPUMTLCommandBuffer

- (nullable instancetype)initWithQueue:(AMDMacGPUMTLCommandQueue *)queue
                      runtimeCmdBuffer:(amdmacgpu_mtl_command_buffer_t)runtimeCmd {
    self = [super init];
    if (!self) {
        amdmacgpu_mtl_command_buffer_destroy(runtimeCmd);
        return nil;
    }
    _queue = queue;
    _runtimeCmd = runtimeCmd;
    _status = MTLCommandBufferStatusNotEnqueued;
    _fenceSeq = 0;
    return self;
}

- (void)dealloc {
    if (_runtimeCmd) {
        amdmacgpu_mtl_command_buffer_destroy(_runtimeCmd);
        _runtimeCmd = NULL;
    }
}

- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    if (aProtocol == @protocol(MTLCommandBuffer)) {
        return YES;
    }
    return [super conformsToProtocol:aProtocol];
}

- (AMDMacGPUMTLCommandQueue *)commandQueue {
    return _queue;
}

- (AMDMacGPUMTLDevice *)device {
    return _queue.device;
}

- (MTLCommandBufferStatus)status {
    return _status;
}

- (nullable NSError *)error {
    return _error;
}

- (uint64_t)submittedFenceSeq {
    return _fenceSeq;
}

- (uint32_t)dispatchCount {
    return amdmacgpu_mtl_command_buffer_dispatch_count(_runtimeCmd);
}

- (uint32_t)executionBackendFlags {
    return amdmacgpu_mtl_command_buffer_backend_flags(_runtimeCmd);
}

- (nullable AMDMacGPUMTLComputeCommandEncoder *)computeCommandEncoder {
    amdmacgpu_mtl_compute_encoder_t raw = amdmacgpu_mtl_compute_encoder_create(_runtimeCmd);
    if (!raw) return nil;
    return [[AMDMacGPUMTLComputeCommandEncoder alloc] initWithCommandBuffer:self runtimeEncoder:raw];
}

- (void)enqueue {
    if (_status == MTLCommandBufferStatusNotEnqueued) {
        _status = MTLCommandBufferStatusEnqueued;
    }
}

- (void)commit {
    if (_status >= MTLCommandBufferStatusCommitted) return;

    uint64_t seq = 0;
    int rc = amdmacgpu_mtl_command_buffer_commit(_runtimeCmd, &seq);
    if (rc != 0) {
        _status = MTLCommandBufferStatusError;
        _error = [NSError errorWithDomain:kAMDMacGPUMetalErrorDomain
                                     code:rc
                                 userInfo:@{ NSLocalizedDescriptionKey: @"amdmacgpu_mtl_command_buffer_commit failed" }];
        return;
    }
    _fenceSeq = seq;
    _status = MTLCommandBufferStatusCommitted;
}

- (void)waitUntilScheduled {
    if (_status == MTLCommandBufferStatusCommitted) {
        _status = MTLCommandBufferStatusScheduled;
    }
}

- (void)waitUntilCompleted {
    if (_status == MTLCommandBufferStatusCompleted || _status == MTLCommandBufferStatusError) {
        return;
    }
    int rc = amdmacgpu_mtl_command_buffer_wait(_runtimeCmd, UINT64_MAX);
    if (rc != 0) {
        _status = MTLCommandBufferStatusError;
        _error = [NSError errorWithDomain:kAMDMacGPUMetalErrorDomain
                                     code:rc
                                 userInfo:@{ NSLocalizedDescriptionKey: @"amdmacgpu_mtl_command_buffer_wait failed" }];
        return;
    }
    _status = MTLCommandBufferStatusCompleted;
}

@end

// ============================================================================
// AMDMacGPUMTLLibrary & AMDMacGPUMTLFunction
// ============================================================================

@implementation AMDMacGPUMTLLibrary

- (nullable instancetype)initWithDevice:(AMDMacGPUMTLDevice *)device
                         runtimeLibrary:(amdmacgpu_mtl_library_t)runtimeLib {
    self = [super init];
    if (!self) {
        amdmacgpu_mtl_library_destroy(runtimeLib);
        return nil;
    }
    _device = device;
    _runtimeLib = runtimeLib;

    uint32_t count = amdmacgpu_mtl_library_function_count(runtimeLib);
    NSMutableArray<NSString *> *names = [NSMutableArray arrayWithCapacity:count];
    for (uint32_t i = 0; i < count; ++i) {
        const char *fn = amdmacgpu_mtl_library_function_name(runtimeLib, i);
        if (fn) {
            [names addObject:[NSString stringWithUTF8String:fn]];
        }
    }
    _functionNames = [names copy];
    return self;
}

- (void)dealloc {
    if (_runtimeLib) {
        amdmacgpu_mtl_library_destroy(_runtimeLib);
        _runtimeLib = NULL;
    }
}

- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    if (aProtocol == @protocol(MTLLibrary)) {
        return YES;
    }
    return [super conformsToProtocol:aProtocol];
}

- (AMDMacGPUMTLDevice *)device {
    return _device;
}

- (NSArray<NSString *> *)functionNames {
    return _functionNames;
}

- (nullable AMDMacGPUMTLFunction *)newFunctionWithName:(NSString *)functionName {
    if (!functionName || functionName.length == 0) return nil;
    amdmacgpu_mtl_function_t raw =
        amdmacgpu_mtl_library_new_function(_runtimeLib, functionName.UTF8String);
    if (!raw) return nil;
    return [[AMDMacGPUMTLFunction alloc] initWithLibrary:self runtimeFunction:raw];
}

@end

@implementation AMDMacGPUMTLFunction

- (nullable instancetype)initWithLibrary:(AMDMacGPUMTLLibrary *)library
                         runtimeFunction:(amdmacgpu_mtl_function_t)runtimeFunc {
    self = [super init];
    if (!self) {
        amdmacgpu_mtl_function_destroy(runtimeFunc);
        return nil;
    }
    _library = library;
    _runtimeFunc = runtimeFunc;
    const char *cName = amdmacgpu_mtl_function_get_name(runtimeFunc);
    _fnName = cName ? [NSString stringWithUTF8String:cName] : @"";
    return self;
}

- (void)dealloc {
    if (_runtimeFunc) {
        amdmacgpu_mtl_function_destroy(_runtimeFunc);
        _runtimeFunc = NULL;
    }
}

- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    if (aProtocol == @protocol(MTLFunction)) {
        return YES;
    }
    return [super conformsToProtocol:aProtocol];
}

- (AMDMacGPUMTLDevice *)device {
    return _library.device;
}

- (NSString *)name {
    return _fnName;
}

- (MTLFunctionType)functionType {
    return MTLFunctionTypeKernel;
}

@end

// ============================================================================
// AMDMacGPUMTLComputePipelineState
// ============================================================================

@implementation AMDMacGPUMTLComputePipelineState

- (nullable instancetype)initWithDevice:(AMDMacGPUMTLDevice *)device
                        runtimePipeline:(amdmacgpu_mtl_compute_pipeline_t)runtimePso {
    self = [super init];
    if (!self) {
        amdmacgpu_mtl_compute_pipeline_destroy(runtimePso);
        return nil;
    }
    _device = device;
    _runtimePso = runtimePso;
    if (amdmacgpu_mtl_compute_pipeline_get_info(runtimePso, &_psoInfo) != 0) {
        amdmacgpu_mtl_compute_pipeline_destroy(runtimePso);
        _runtimePso = NULL;
        return nil;
    }
    return self;
}

- (void)dealloc {
    if (_runtimePso) {
        amdmacgpu_mtl_compute_pipeline_destroy(_runtimePso);
        _runtimePso = NULL;
    }
}

- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    if (aProtocol == @protocol(MTLComputePipelineState)) {
        return YES;
    }
    return [super conformsToProtocol:aProtocol];
}

- (AMDMacGPUMTLDevice *)device {
    return _device;
}

- (NSUInteger)maxTotalThreadsPerThreadgroup {
    return (NSUInteger)_psoInfo.max_total_threads_per_threadgroup;
}

- (NSUInteger)threadExecutionWidth {
    return (NSUInteger)_psoInfo.thread_execution_width;
}

- (NSUInteger)staticThreadgroupMemoryLength {
    return (NSUInteger)_psoInfo.static_threadgroup_memory_length;
}

- (uint32_t)pipelineFlags {
    return _psoInfo.pipeline_flags;
}

- (uint32_t)spirvWordCount {
    return _psoInfo.spirv_word_count;
}

@end

// ============================================================================
// AMDMacGPUMTLComputeCommandEncoder
// ============================================================================

@implementation AMDMacGPUMTLComputeCommandEncoder

- (nullable instancetype)initWithCommandBuffer:(AMDMacGPUMTLCommandBuffer *)cmdBuffer
                                runtimeEncoder:(amdmacgpu_mtl_compute_encoder_t)runtimeEnc {
    self = [super init];
    if (!self) {
        amdmacgpu_mtl_compute_encoder_destroy(runtimeEnc);
        return nil;
    }
    _cmdBuffer = cmdBuffer;
    _runtimeEnc = runtimeEnc;
    _ended = NO;
    return self;
}

- (void)dealloc {
    if (_runtimeEnc) {
        if (!_ended) {
            (void)amdmacgpu_mtl_compute_encoder_end(_runtimeEnc);
            _ended = YES;
        }
        amdmacgpu_mtl_compute_encoder_destroy(_runtimeEnc);
        _runtimeEnc = NULL;
    }
}

- (BOOL)conformsToProtocol:(Protocol *)aProtocol {
    if (aProtocol == @protocol(MTLComputeCommandEncoder) ||
        aProtocol == @protocol(MTLCommandEncoder)) {
        return YES;
    }
    return [super conformsToProtocol:aProtocol];
}

- (AMDMacGPUMTLDevice *)device {
    return _cmdBuffer.device;
}

- (void)setComputePipelineState:(AMDMacGPUMTLComputePipelineState *)state {
    if (_ended || !state || !state->_runtimePso) return;
    (void)amdmacgpu_mtl_compute_encoder_set_pipeline(_runtimeEnc, state->_runtimePso);
}

- (void)setBuffer:(nullable AMDMacGPUMTLBuffer *)buffer
           offset:(NSUInteger)offset
          atIndex:(NSUInteger)index {
    if (_ended) return;
    amdmacgpu_mtl_buffer_t raw = buffer ? buffer->_runtimeBuf : NULL;
    (void)amdmacgpu_mtl_compute_encoder_set_buffer(_runtimeEnc, raw, (uint64_t)offset, (uint32_t)index);
}

- (void)setBytes:(const void *)bytes
          length:(NSUInteger)length
         atIndex:(NSUInteger)index {
    if (_ended || !bytes || length == 0) return;
    (void)amdmacgpu_mtl_compute_encoder_set_bytes(_runtimeEnc, bytes, (uint64_t)length, (uint32_t)index);
}

- (void)setThreadgroupMemoryLength:(NSUInteger)length
                           atIndex:(NSUInteger)index {
    if (_ended) return;
    (void)amdmacgpu_mtl_compute_encoder_set_threadgroup_memory(_runtimeEnc, (uint64_t)length, (uint32_t)index);
}

- (void)dispatchThreadgroups:(MTLSize)threadgroupsPerGrid
       threadsPerThreadgroup:(MTLSize)threadsPerThreadgroup {
    if (_ended) return;
    (void)amdmacgpu_mtl_compute_encoder_dispatch_threadgroups(
        _runtimeEnc,
        (uint32_t)threadgroupsPerGrid.width,
        (uint32_t)threadgroupsPerGrid.height,
        (uint32_t)threadgroupsPerGrid.depth,
        (uint32_t)threadsPerThreadgroup.width,
        (uint32_t)threadsPerThreadgroup.height,
        (uint32_t)threadsPerThreadgroup.depth);
}

- (void)dispatchThreads:(MTLSize)threadsPerGrid
  threadsPerThreadgroup:(MTLSize)threadsPerThreadgroup {
    if (_ended) return;
    (void)amdmacgpu_mtl_compute_encoder_dispatch_threads(
        _runtimeEnc,
        (uint32_t)threadsPerGrid.width,
        (uint32_t)threadsPerGrid.height,
        (uint32_t)threadsPerGrid.depth,
        (uint32_t)threadsPerThreadgroup.width,
        (uint32_t)threadsPerThreadgroup.height,
        (uint32_t)threadsPerThreadgroup.depth);
}

- (void)endEncoding {
    if (_ended || !_runtimeEnc) return;
    (void)amdmacgpu_mtl_compute_encoder_end(_runtimeEnc);
    _ended = YES;
}

@end

// ============================================================================
// C Entry Point
// ============================================================================

id<MTLDevice> _Nullable AMDMacGPUCreateSystemDefaultDevice(void) {
    AMDMacGPUMTLDevice *dev = [AMDMacGPUMTLDevice createDefaultDevice];
    return (id<MTLDevice>)dev;
}