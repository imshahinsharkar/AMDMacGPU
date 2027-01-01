/*
 * AMDMacGPU Darwin-only declarations (not part of libdrm or the kernel UAPI).
 * Values must match the Rust constants in src/drm_shim.rs.
 */
#ifndef AMDMACGPU_DARWIN_H
#define AMDMACGPU_DARWIN_H

#include <stdint.h>
#include <libdrm/amdgpu.h>

/* Sentinel fd that selects the in-memory mock transport (host/CI tests). */
#define AMDGPU_DARWIN_MOCK_FD (-42)

/* Command-submission flags (amdgpu_cs_request.flags). */
#define AMDGPU_CS_FLAG_USE_RELEASE_MEM (1ULL << 0)
#define AMDGPU_CS_FLAG_DRY_RUN_ONLY    (1ULL << 1)

/* Darwin extension: query the kernel-assigned flat GPU VA of a BO. */
int amdgpu_darwin_bo_get_gpu_addr(amdgpu_bo_handle buf_handle, uint64_t *gpu_addr_out);

#endif /* AMDMACGPU_DARWIN_H */
