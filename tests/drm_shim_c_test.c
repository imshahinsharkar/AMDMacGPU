/*
 * Copyright (c) 2026 Shahin Sharkar
 * SPDX-License-Identifier: MIT
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../userspace/metal-bundle/include/amdgpu_darwin_drm.h"

static void verify_c_abi_sizes(void) {
    assert(sizeof(struct amdgpu_gpu_info) == 416);
    assert(offsetof(struct amdgpu_gpu_info, ids_flags) == 16);
    assert(offsetof(struct amdgpu_gpu_info, pci_rev_id) == 412);

    assert(sizeof(struct drm_amdgpu_heap_info) == 32);
    assert(sizeof(struct drm_amdgpu_memory_info) == 96);
    assert(sizeof(struct drm_amdgpu_info_hw_ip) == 32);

    assert(sizeof(struct amdgpu_bo_alloc_request) == 32);
    assert(offsetof(struct amdgpu_bo_alloc_request, flags) == 24);

    assert(sizeof(struct amdgpu_bo_metadata) == 280);
    assert(sizeof(struct amdgpu_bo_info) == 312);

    assert(sizeof(struct amdgpu_cs_ib_info) == 24);
    assert(offsetof(struct amdgpu_cs_ib_info, ib_mc_address) == 8);

    assert(sizeof(struct amdgpu_cs_fence) == 32);
    assert(offsetof(struct amdgpu_cs_fence, fence) == 24);

    assert(sizeof(struct amdgpu_cs_request) == 80);
    assert(offsetof(struct amdgpu_cs_request, seq_no) == 56);
}

int main(void) {
    verify_c_abi_sizes();

    uint32_t major = 0, minor = 0;
    amdgpu_device_handle dev = NULL;
    assert(amdgpu_device_initialize(AMDGPU_DARWIN_MOCK_FD, &major, &minor, &dev) == 0);
    assert(major == 3 && minor >= 50 && dev != NULL);

    /* 1. Device, Memory & HW IP queries */
    struct amdgpu_gpu_info gpu_info;
    memset(&gpu_info, 0, sizeof(gpu_info));
    assert(amdgpu_query_gpu_info(dev, &gpu_info) == 0);
    assert(gpu_info.asic_id == 0x747Eu);
    assert(gpu_info.family_id == AMDGPU_FAMILY_GC_11_0_0);

    uint32_t accel_working = 0;
    assert(amdgpu_query_info(dev, AMDGPU_INFO_ACCEL_WORKING, sizeof(accel_working), &accel_working) == 0);
    assert(accel_working == 1u);

    struct drm_amdgpu_memory_info mem_before;
    memset(&mem_before, 0, sizeof(mem_before));
    assert(amdgpu_query_info(dev, AMDGPU_INFO_MEMORY, sizeof(mem_before), &mem_before) == 0);
    assert(mem_before.vram.total_heap_size == (16ULL * 1024ULL * 1024ULL * 1024ULL));
    assert(mem_before.gtt.total_heap_size == (128ULL * 1024ULL * 1024ULL));

    uint32_t gfx_count = 0;
    assert(amdgpu_query_hw_ip_count(dev, AMDGPU_HW_IP_GFX, &gfx_count) == 0);
    assert(gfx_count == 1u);

    struct drm_amdgpu_info_hw_ip gfx_ip;
    memset(&gfx_ip, 0, sizeof(gfx_ip));
    assert(amdgpu_query_hw_ip_info(dev, AMDGPU_HW_IP_GFX, 0, &gfx_ip) == 0);
    assert(gfx_ip.hw_ip_version_major == 11u);
    assert(gfx_ip.available_rings == 1u);

    /* 2. Allocate GTT IB BO + VRAM BO, set metadata, map CPU pointer */
    struct amdgpu_bo_alloc_request gtt_req;
    memset(&gtt_req, 0, sizeof(gtt_req));
    gtt_req.alloc_size = 8192;
    gtt_req.phys_alignment = 4096;
    gtt_req.preferred_heap = AMDGPU_GEM_DOMAIN_GTT;
    gtt_req.flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED;

    amdgpu_bo_handle ib_bo = NULL;
    assert(amdgpu_bo_alloc(dev, &gtt_req, &ib_bo) == 0);
    assert(ib_bo != NULL);

    struct amdgpu_bo_metadata meta;
    memset(&meta, 0, sizeof(meta));
    meta.tiling_info = 0x12345678ULL;
    meta.size_metadata = 16;
    meta.umd_metadata[0] = 0xCAFEBABEu;
    assert(amdgpu_bo_set_metadata(ib_bo, &meta) == 0);

    struct amdgpu_bo_info bo_info;
    memset(&bo_info, 0, sizeof(bo_info));
    assert(amdgpu_bo_query_info(ib_bo, &bo_info) == 0);
    assert(bo_info.alloc_size == 8192);
    assert(bo_info.metadata.tiling_info == 0x12345678ULL);
    assert(bo_info.metadata.umd_metadata[0] == 0xCAFEBABEu);

    void *cpu_ptr = NULL;
    assert(amdgpu_bo_cpu_map(ib_bo, &cpu_ptr) == 0);
    assert(cpu_ptr != NULL);
    uint32_t *ib_words = (uint32_t *)cpu_ptr;
    for (int i = 0; i < 8; ++i) {
        ib_words[i] = 0xFFFF1000u; /* PACKET3_NOP */
    }
    assert(amdgpu_bo_cpu_unmap(ib_bo) == 0);

    uint64_t flat_gpu_addr = 0;
    assert(amdgpu_darwin_bo_get_gpu_addr(ib_bo, &flat_gpu_addr) == 0);
    assert(flat_gpu_addr != 0);

    struct amdgpu_bo_alloc_request vram_req;
    memset(&vram_req, 0, sizeof(vram_req));
    vram_req.alloc_size = 65536;
    vram_req.phys_alignment = 4096;
    vram_req.preferred_heap = AMDGPU_GEM_DOMAIN_VRAM;
    vram_req.flags = AMDGPU_GEM_CREATE_NO_CPU_ACCESS;

    amdgpu_bo_handle vram_bo = NULL;
    assert(amdgpu_bo_alloc(dev, &vram_req, &vram_bo) == 0);

    /* 3. Create Context, BO List, VA Alias, Submit two CS requests, Wait Fences */
    amdgpu_context_handle ctx = NULL;
    assert(amdgpu_cs_ctx_create(dev, &ctx) == 0);

    amdgpu_bo_handle res_arr[2] = { ib_bo, vram_bo };
    amdgpu_bo_list_handle bo_list = NULL;
    assert(amdgpu_bo_list_create(dev, 2, res_arr, NULL, &bo_list) == 0);

    uint64_t va_addr = 0;
    amdgpu_va_handle va_handle = NULL;
    assert(amdgpu_va_range_alloc(dev, amdgpu_gpu_va_range_general, 8192, 4096, 0, &va_addr, &va_handle, 0) == 0);
    assert(amdgpu_bo_va_op(ib_bo, 0, 8192, va_addr, AMDGPU_VM_PAGE_READABLE, AMDGPU_VA_OP_MAP) == 0);

    struct amdgpu_cs_ib_info ibs[2];
    memset(ibs, 0, sizeof(ibs));
    ibs[0].ib_mc_address = flat_gpu_addr;      /* Direct flat GPU address */
    ibs[0].size = 4;
    ibs[1].ib_mc_address = va_addr + 16;       /* VA alias with 16-byte offset */
    ibs[1].size = 4;

    struct amdgpu_cs_request cs_req;
    memset(&cs_req, 0, sizeof(cs_req));
    cs_req.flags = AMDGPU_CS_FLAG_USE_RELEASE_MEM;
    cs_req.ip_type = AMDGPU_HW_IP_GFX;
    cs_req.number_of_ibs = 2;
    cs_req.ibs = ibs;
    cs_req.resources = bo_list;

    assert(amdgpu_cs_submit(ctx, 0, &cs_req, 1) == 0);
    assert(cs_req.seq_no == 2ULL);

    struct amdgpu_cs_fence fence;
    memset(&fence, 0, sizeof(fence));
    fence.context = ctx;
    fence.ip_type = AMDGPU_HW_IP_GFX;
    fence.fence = cs_req.seq_no;

    uint32_t expired = 0;
    assert(amdgpu_cs_query_fence_status(&fence, AMDGPU_TIMEOUT_INFINITE, 0, &expired) == 0);
    assert(expired == 1u);

    uint32_t status = 0, first = 99;
    assert(amdgpu_cs_wait_fences(&fence, 1, true, AMDGPU_TIMEOUT_INFINITE, &status, &first) == 0);
    assert(status == 1u && first == 0u);

    /* 4. Clean teardown & zero-leak verification */
    assert(amdgpu_bo_va_op(ib_bo, 0, 8192, va_addr, 0, AMDGPU_VA_OP_UNMAP) == 0);
    assert(amdgpu_va_range_free(va_handle) == 0);
    assert(amdgpu_bo_list_destroy(bo_list) == 0);
    assert(amdgpu_cs_ctx_free(ctx) == 0);
    assert(amdgpu_bo_free(vram_bo) == 0);
    assert(amdgpu_bo_free(ib_bo) == 0);

    struct drm_amdgpu_memory_info mem_after;
    memset(&mem_after, 0, sizeof(mem_after));
    assert(amdgpu_query_info(dev, AMDGPU_INFO_MEMORY, sizeof(mem_after), &mem_after) == 0);
    assert(mem_after.vram.heap_usage == mem_before.vram.heap_usage);
    assert(mem_after.gtt.heap_usage == mem_before.gtt.heap_usage);

    assert(amdgpu_device_deinitialize(dev) == 0);

    printf("drm_shim_c_test: all C ABI & winsys assertions passed.\n");
    return 0;
}
