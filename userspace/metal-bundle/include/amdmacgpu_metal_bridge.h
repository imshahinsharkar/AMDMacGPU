/*
 * Copyright (c) 2026 Shahin Sharkar
 * SPDX-License-Identifier: MIT
 *
 * C ABI between AMDMacGPUMetal.bundle (Objective-C) and the Rust
 * metal_runtime / drm_shim / metal2vulkan-runtime layer.
 */

#ifndef AMDMACGPU_METAL_BRIDGE_H
#define AMDMACGPU_METAL_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AMDMACGPU_MTL_RUNTIME_FLAG_MOCK_BACKEND   (1u << 0)
#define AMDMACGPU_MTL_RUNTIME_FLAG_AIR_TRANSLATE  (1u << 1)
#define AMDMACGPU_MTL_RUNTIME_FLAG_VULKAN_RUNTIME (1u << 2)
#define AMDMACGPU_MTL_RUNTIME_FLAG_VK_ICD_SET     (1u << 3)

typedef struct AmdMacGpuMtlDevice        *amdmacgpu_mtl_device_t;
typedef struct AmdMacGpuMtlBuffer        *amdmacgpu_mtl_buffer_t;
typedef struct AmdMacGpuMtlCommandQueue  *amdmacgpu_mtl_command_queue_t;
typedef struct AmdMacGpuMtlCommandBuffer *amdmacgpu_mtl_command_buffer_t;
typedef struct AmdMacGpuMtlLibrary       *amdmacgpu_mtl_library_t;

struct amdmacgpu_mtl_device_info {
    uint32_t vendor_id;
    uint32_t device_id;
    uint32_t family_id;
    uint32_t runtime_flags;
    uint64_t registry_id;
    uint64_t recommended_max_working_set_size;
    uint64_t max_buffer_length;
    uint8_t  has_unified_memory;
    uint8_t  is_low_power;
    uint8_t  is_headless;
    uint8_t  reserved[5];
};

/* Device lifecycle & metadata */
amdmacgpu_mtl_device_t amdmacgpu_mtl_device_create(void);
void                   amdmacgpu_mtl_device_destroy(amdmacgpu_mtl_device_t dev);
int                    amdmacgpu_mtl_device_get_info(amdmacgpu_mtl_device_t dev,
                                                     struct amdmacgpu_mtl_device_info *out_info);
const char            *amdmacgpu_mtl_device_get_name(amdmacgpu_mtl_device_t dev);

/* MTLBuffer backed by drm_shim BOs (GTT / VRAM) */
amdmacgpu_mtl_buffer_t amdmacgpu_mtl_buffer_create(amdmacgpu_mtl_device_t dev,
                                                   uint64_t length,
                                                   uint32_t storage_mode,
                                                   const void *initial_bytes);
void                   amdmacgpu_mtl_buffer_destroy(amdmacgpu_mtl_buffer_t buf);
void                  *amdmacgpu_mtl_buffer_contents(amdmacgpu_mtl_buffer_t buf);
uint64_t               amdmacgpu_mtl_buffer_length(amdmacgpu_mtl_buffer_t buf);
uint64_t               amdmacgpu_mtl_buffer_gpu_address(amdmacgpu_mtl_buffer_t buf);

/* MTLCommandQueue & MTLCommandBuffer backed by drm_shim CS + 64-bit fences */
amdmacgpu_mtl_command_queue_t  amdmacgpu_mtl_command_queue_create(amdmacgpu_mtl_device_t dev);
void                           amdmacgpu_mtl_command_queue_destroy(amdmacgpu_mtl_command_queue_t queue);

amdmacgpu_mtl_command_buffer_t amdmacgpu_mtl_command_buffer_create(amdmacgpu_mtl_command_queue_t queue);
void                           amdmacgpu_mtl_command_buffer_destroy(amdmacgpu_mtl_command_buffer_t cmd);
int                            amdmacgpu_mtl_command_buffer_commit(amdmacgpu_mtl_command_buffer_t cmd,
                                                                   uint64_t *fence_seq_out);
int                            amdmacgpu_mtl_command_buffer_wait(amdmacgpu_mtl_command_buffer_t cmd,
                                                                 uint64_t timeout_ns);

/* MTLLibrary backed by .metallib / AIR parser (and metal2vulkan when enabled) */
amdmacgpu_mtl_library_t amdmacgpu_mtl_library_create_from_data(amdmacgpu_mtl_device_t dev,
                                                               const uint8_t *bytes,
                                                               size_t len);
void                    amdmacgpu_mtl_library_destroy(amdmacgpu_mtl_library_t lib);
uint32_t                amdmacgpu_mtl_library_function_count(amdmacgpu_mtl_library_t lib);
const char             *amdmacgpu_mtl_library_function_name(amdmacgpu_mtl_library_t lib,
                                                            uint32_t index);

#ifdef __cplusplus
}
#endif

#endif /* AMDMACGPU_METAL_BRIDGE_H */
