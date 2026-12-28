/*
 * Copyright (c) 2026 Shahin Sharkar
 * SPDX-License-Identifier: MIT
 *
 * Darwin libdrm_amdgpu-compatible winsys transport header for Mesa RADV
 * backed by AMDGPUBringupUserClient (IOKit).
 */

#ifndef AMDGPU_DARWIN_DRM_H
#define AMDGPU_DARWIN_DRM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sentinel fd that selects the in-memory mock transport for host/CI tests */
#define AMDGPU_DARWIN_MOCK_FD (-42)

/* Family IDs matching Linux include/uapi/drm/amdgpu_drm.h */
#define AMDGPU_FAMILY_UNKNOWN     0u
#define AMDGPU_FAMILY_RV          142u /* GFX9 / Vega APUs (Raven/Renoir/Cezanne/Barcelo) */
#define AMDGPU_FAMILY_NV          143u /* Navi 1x / Navi 2x (RDNA 1 / RDNA 2) */
#define AMDGPU_FAMILY_GC_11_0_0   145u /* Navi 3x / Phoenix (RDNA 3) */
#define AMDGPU_FAMILY_GC_12_0_0   152u /* Navi 4x (RDNA 4) */

/* ids_flags bits */
#define AMDGPU_IDS_FLAGS_FUSION   0x1ULL /* Integrated APU */

/* GEM memory domains */
#define AMDGPU_GEM_DOMAIN_CPU     0x1u
#define AMDGPU_GEM_DOMAIN_GTT     0x2u
#define AMDGPU_GEM_DOMAIN_VRAM    0x4u
#define AMDGPU_GEM_DOMAIN_GDS     0x8u
#define AMDGPU_GEM_DOMAIN_GWS     0x10u
#define AMDGPU_GEM_DOMAIN_OA      0x20u

/* GEM create flags */
#define AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED (1ULL << 0)
#define AMDGPU_GEM_CREATE_NO_CPU_ACCESS       (1ULL << 1)
#define AMDGPU_GEM_CREATE_CPU_GTT_USWC        (1ULL << 2)
#define AMDGPU_GEM_CREATE_VRAM_CLEARED        (1ULL << 3)

/* Hardware IP block types */
#define AMDGPU_HW_IP_GFX          0u
#define AMDGPU_HW_IP_COMPUTE      1u
#define AMDGPU_HW_IP_DMA          2u
#define AMDGPU_HW_IP_UVD          3u
#define AMDGPU_HW_IP_VCE          4u
#define AMDGPU_HW_IP_UVD_ENC      5u
#define AMDGPU_HW_IP_VCN_DEC      6u
#define AMDGPU_HW_IP_VCN_ENC      7u
#define AMDGPU_HW_IP_VCN_JPEG     8u
#define AMDGPU_HW_IP_NUM          9u

/* amdgpu_query_info selectors */
#define AMDGPU_INFO_ACCEL_WORKING 0x00u
#define AMDGPU_INFO_HW_IP_INFO    0x02u
#define AMDGPU_INFO_HW_IP_COUNT   0x03u
#define AMDGPU_INFO_DEV_INFO      0x16u
#define AMDGPU_INFO_MEMORY        0x19u

/* VA range types and operations */
enum amdgpu_gpu_va_range {
    amdgpu_gpu_va_range_general = 0
};

#define AMDGPU_VA_OP_MAP          1u
#define AMDGPU_VA_OP_UNMAP        2u
#define AMDGPU_VA_OP_CLEAR        3u
#define AMDGPU_VA_OP_REPLACE      4u

#define AMDGPU_VM_PAGE_READABLE   (1ULL << 1)
#define AMDGPU_VM_PAGE_WRITEABLE  (1ULL << 2)
#define AMDGPU_VM_PAGE_EXECUTABLE (1ULL << 3)

/* CS submission flags */
#define AMDGPU_CS_FLAG_USE_RELEASE_MEM (1ULL << 0)
#define AMDGPU_CS_FLAG_DRY_RUN_ONLY    (1ULL << 1)

/* Infinite fence wait timeout */
#define AMDGPU_TIMEOUT_INFINITE   0xffffffffffffffffULL

/* Opaque handles matching upstream libdrm_amdgpu */
typedef struct amdgpu_device  *amdgpu_device_handle;
typedef struct amdgpu_bo      *amdgpu_bo_handle;
typedef struct amdgpu_bo_list *amdgpu_bo_list_handle;
typedef struct amdgpu_context *amdgpu_context_handle;
typedef struct amdgpu_va      *amdgpu_va_handle;

struct amdgpu_gpu_info {
    uint32_t asic_id;
    uint32_t chip_rev;
    uint32_t chip_external_rev;
    uint32_t family_id;
    uint64_t ids_flags;
    uint64_t max_engine_clk;
    uint64_t max_memory_clk;
    uint32_t num_shader_engines;
    uint32_t num_shader_arrays_per_engine;
    uint32_t avail_quad_shader_pipes;
    uint32_t max_quad_shader_pipes;
    uint32_t cache_entries_per_quad_pipe;
    uint32_t num_hw_gfx_contexts;
    uint32_t rb_pipes;
    uint32_t enabled_rb_pipes_mask;
    uint32_t gpu_counter_freq;
    uint32_t backend_disable[4];
    uint32_t mc_arb_ramcfg;
    uint32_t gb_addr_cfg;
    uint32_t gb_tile_mode[32];
    uint32_t gb_macro_tile_mode[16];
    uint32_t pa_sc_raster_cfg[4];
    uint32_t pa_sc_raster_cfg1[4];
    uint32_t cu_active_number;
    uint32_t cu_ao_mask;
    uint32_t cu_bitmap[4][4];
    uint32_t vram_type;
    uint32_t vram_bit_width;
    uint32_t ce_ram_size;
    uint32_t vce_harvest_config;
    uint32_t pci_rev_id;
};

struct drm_amdgpu_heap_info {
    uint64_t total_heap_size;
    uint64_t usable_heap_size;
    uint64_t heap_usage;
    uint64_t max_allocation;
};

struct drm_amdgpu_memory_info {
    struct drm_amdgpu_heap_info vram;
    struct drm_amdgpu_heap_info cpu_accessible_vram;
    struct drm_amdgpu_heap_info gtt;
};

struct drm_amdgpu_info_hw_ip {
    uint32_t hw_ip_version_major;
    uint32_t hw_ip_version_minor;
    uint64_t capabilities_flags;
    uint32_t ib_start_alignment;
    uint32_t ib_size_alignment;
    uint32_t available_rings;
    uint32_t ip_discovery_version;
};

struct amdgpu_bo_alloc_request {
    uint64_t alloc_size;
    uint64_t phys_alignment;
    uint32_t preferred_heap;
    uint64_t flags;
};

struct amdgpu_bo_metadata {
    uint64_t flags;
    uint64_t tiling_info;
    uint32_t size_metadata;
    uint32_t umd_metadata[64];
};

struct amdgpu_bo_info {
    uint64_t alloc_size;
    uint64_t phys_alignment;
    uint32_t preferred_heap;
    uint64_t alloc_flags;
    struct amdgpu_bo_metadata metadata;
};

struct amdgpu_cs_ib_info {
    uint32_t flags;
    uint64_t ib_mc_address;
    uint32_t size; /* size in 32-bit dwords */
};

struct amdgpu_cs_fence {
    amdgpu_context_handle context;
    uint32_t ip_type;
    uint32_t ip_instance;
    uint32_t ring;
    uint64_t fence;
};

struct amdgpu_cs_fence_info {
    amdgpu_bo_handle handle;
    uint64_t offset;
};

struct amdgpu_cs_request {
    uint64_t flags;
    uint32_t ip_type;
    uint32_t ip_instance;
    uint32_t ring;
    uint32_t number_of_ibs;
    struct amdgpu_cs_ib_info *ibs;
    amdgpu_bo_list_handle resources;
    uint32_t number_of_dependencies;
    struct amdgpu_cs_fence *dependencies;
    uint64_t seq_no;
    struct amdgpu_cs_fence_info fence_info;
};

/* Device initialization & queries */
int amdgpu_device_initialize(int fd,
                             uint32_t *major_version,
                             uint32_t *minor_version,
                             amdgpu_device_handle *device_handle);

int amdgpu_darwin_device_initialize_mock(uint32_t *major_version,
                                         uint32_t *minor_version,
                                         amdgpu_device_handle *device_handle);

int amdgpu_device_deinitialize(amdgpu_device_handle device_handle);

int amdgpu_query_gpu_info(amdgpu_device_handle dev,
                          struct amdgpu_gpu_info *info);

int amdgpu_query_info(amdgpu_device_handle dev,
                      unsigned info_id,
                      unsigned size,
                      void *value);

int amdgpu_query_hw_ip_count(amdgpu_device_handle dev,
                             unsigned type,
                             uint32_t *count);

int amdgpu_query_hw_ip_info(amdgpu_device_handle dev,
                            unsigned type,
                            unsigned ip_instance,
                            struct drm_amdgpu_info_hw_ip *info);

/* Buffer Objects (BOs) & VA management */
int amdgpu_bo_alloc(amdgpu_device_handle dev,
                    struct amdgpu_bo_alloc_request *alloc_buffer,
                    amdgpu_bo_handle *buf_handle);

int amdgpu_bo_free(amdgpu_bo_handle buf_handle);

int amdgpu_bo_cpu_map(amdgpu_bo_handle buf_handle, void **cpu);

int amdgpu_bo_cpu_unmap(amdgpu_bo_handle buf_handle);

int amdgpu_bo_query_info(amdgpu_bo_handle buf_handle,
                         struct amdgpu_bo_info *info);

int amdgpu_bo_set_metadata(amdgpu_bo_handle buf_handle,
                           struct amdgpu_bo_metadata *info);

/* Darwin extension: query kernel-assigned flat GPU VA directly */
int amdgpu_darwin_bo_get_gpu_addr(amdgpu_bo_handle buf_handle,
                                  uint64_t *gpu_addr_out);

int amdgpu_va_range_alloc(amdgpu_device_handle dev,
                          enum amdgpu_gpu_va_range va_range_type,
                          uint64_t size,
                          uint64_t va_base_alignment,
                          uint64_t va_base_required,
                          uint64_t *va_base_allocated,
                          amdgpu_va_handle *va_range_handle,
                          uint64_t flags);

int amdgpu_va_range_free(amdgpu_va_handle va_range_handle);

int amdgpu_bo_va_op(amdgpu_bo_handle bo,
                    uint64_t offset,
                    uint64_t size,
                    uint64_t addr,
                    uint64_t flags,
                    uint32_t ops);

/* Contexts, BO lists, Command Submission & Fences */
int amdgpu_cs_ctx_create(amdgpu_device_handle dev,
                         amdgpu_context_handle *context);

int amdgpu_cs_ctx_free(amdgpu_context_handle context);

int amdgpu_bo_list_create(amdgpu_device_handle dev,
                          uint32_t number_of_resources,
                          amdgpu_bo_handle *resources,
                          uint8_t *resource_prios,
                          amdgpu_bo_list_handle *result);

int amdgpu_bo_list_destroy(amdgpu_bo_list_handle handle);

int amdgpu_cs_submit(amdgpu_context_handle context,
                     uint64_t flags,
                     struct amdgpu_cs_request *ibs_request,
                     uint32_t number_of_requests);

int amdgpu_cs_query_fence_status(struct amdgpu_cs_fence *fence,
                                 uint64_t timeout_ns,
                                 uint32_t flags,
                                 uint32_t *expired);

int amdgpu_cs_wait_fences(struct amdgpu_cs_fence *fences,
                          uint32_t fence_count,
                          bool wait_all,
                          uint64_t timeout_ns,
                          uint32_t *status,
                          uint32_t *first);

#ifdef __cplusplus
}
#endif

#endif /* AMDGPU_DARWIN_DRM_H */
