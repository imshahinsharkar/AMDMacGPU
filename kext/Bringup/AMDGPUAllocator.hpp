// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_ALLOCATOR_HPP
#define AMDGPU_ALLOCATOR_HPP

#include <stddef.h>
#include <stdint.h>
#include "AMDGPUDeviceTable.hpp"

// Safe VRAM carveout margins (preserves UEFI GOP framebuffer at bottom & IP Discovery/PSP at top)
static constexpr uint64_t kVramReserveBottomStandard = 64ULL * 1024ULL * 1024ULL;
static constexpr uint64_t kVramReserveTopStandard    = 32ULL * 1024ULL * 1024ULL;
static constexpr uint64_t kVramReserveBottomSmall    = 16ULL * 1024ULL * 1024ULL;
static constexpr uint64_t kVramReserveTopSmall       = 8ULL * 1024ULL * 1024ULL;

// GPU page size used by VRAM/GART allocations (4 KiB)
static constexpr uint64_t kGpuPageSize               = 4096ULL;

// AMD GMC GART 64-bit Page Table Entry (PTE) bits (Linux amdgpu_vm.h)
static constexpr uint64_t kAmdgpuPteValid            = 1ULL << 0;
static constexpr uint64_t kAmdgpuPteSystem           = 1ULL << 1;
static constexpr uint64_t kAmdgpuPteSnooped          = 1ULL << 2;
static constexpr uint64_t kAmdgpuPteReadable         = 1ULL << 5;
static constexpr uint64_t kAmdgpuPteWriteable        = 1ULL << 6;
static constexpr uint64_t kAmdgpuPtePhysAddrMask     = 0x0000FFFFFFFFF000ULL;
static constexpr uint64_t kAmdgpuPteMtypeVg10Uc      = 2ULL << 57; // GFX9 / Vega MTYPE_UC
static constexpr uint64_t kAmdgpuPteMtypeNv10Uc      = 3ULL << 59; // RDNA 2/3/4 MTYPE_UC

static inline uint64_t amdgpuAlignUp(uint64_t value, uint64_t alignment) {
    if (alignment <= 1ULL) return value;
    const uint64_t rem = value % alignment;
    if (rem == 0ULL) return value;
    const uint64_t add = alignment - rem;
    if (value > UINT64_MAX - add) return 0ULL;
    return value + add;
}

static inline void amdgpuComputeSafeVramArena(uint64_t totalVramBytes,
                                              uint64_t *arenaStartOut,
                                              uint64_t *arenaSizeOut) {
    if (!arenaStartOut || !arenaSizeOut) return;
    *arenaStartOut = 0ULL;
    *arenaSizeOut  = 0ULL;

    if (totalVramBytes > kVramReserveBottomStandard + kVramReserveTopStandard) {
        *arenaStartOut = kVramReserveBottomStandard;
        *arenaSizeOut  = (totalVramBytes - kVramReserveBottomStandard - kVramReserveTopStandard) & ~(kGpuPageSize - 1ULL);
    } else if (totalVramBytes > kVramReserveBottomSmall + kVramReserveTopSmall) {
        *arenaStartOut = kVramReserveBottomSmall;
        *arenaSizeOut  = (totalVramBytes - kVramReserveBottomSmall - kVramReserveTopSmall) & ~(kGpuPageSize - 1ULL);
    }
}

static inline uint64_t amdgpuEncodeGartPte(uint64_t hostPhysAddr, AMDGpuFamily family) {
    const uint64_t mtype = (family == kAmddgpuFamilyVega)
        ? kAmdgpuPteMtypeVg10Uc
        : kAmdgpuPteMtypeNv10Uc;

    return (hostPhysAddr & kAmdgpuPtePhysAddrMask) |
           kAmdgpuPteValid |
           kAmdgpuPteSystem |
           kAmdgpuPteSnooped |
           kAmdgpuPteReadable |
           kAmdgpuPteWriteable |
           mtype;
}

// Deterministic, zero-heap-allocation sorted free-list allocator with adjacent coalescing.
class AMDGpuRangeAllocator {
public:
    static constexpr uint32_t kMaxFreeRanges = 256;

    struct Range {
        uint64_t offset;
        uint64_t size;
    };

    void reset() {
        fBase      = 0ULL;
        fTotalSize = 0ULL;
        fUsedBytes = 0ULL;
        fFreeCount = 0u;
    }

    void init(uint64_t base, uint64_t totalSize) {
        reset();
        fBase      = base;
        fTotalSize = totalSize;
        if (totalSize > 0ULL) {
            fFree[0]   = { base, totalSize };
            fFreeCount = 1u;
        }
    }

    bool alloc(uint64_t size, uint64_t alignment, uint64_t *outAddr) {
        if (!outAddr || size == 0ULL || fTotalSize == 0ULL) return false;
        const uint64_t align = (alignment < kGpuPageSize) ? kGpuPageSize : alignment;
        const uint64_t req   = amdgpuAlignUp(size, kGpuPageSize);
        if (req == 0ULL) return false;

        for (uint32_t i = 0; i < fFreeCount; ++i) {
            const uint64_t start = fFree[i].offset;
            const uint64_t end   = start + fFree[i].size;
            const uint64_t cand  = amdgpuAlignUp(start, align);

            if (cand == 0ULL || cand < start || cand > end || (end - cand) < req) {
                continue;
            }

            const uint64_t prefixLen = cand - start;
            const uint64_t suffixOff = cand + req;
            const uint64_t suffixLen = end - suffixOff;

            if (prefixLen == 0ULL && suffixLen == 0ULL) {
                removeSlot(i);
            } else if (prefixLen == 0ULL) {
                fFree[i].offset = suffixOff;
                fFree[i].size   = suffixLen;
            } else if (suffixLen == 0ULL) {
                fFree[i].size = prefixLen;
            } else {
                if (fFreeCount >= kMaxFreeRanges) {
                    return false;
                }
                fFree[i].size = prefixLen;
                insertSlot(i + 1u, { suffixOff, suffixLen });
            }

            fUsedBytes += req;
            *outAddr = cand;
            return true;
        }

        return false;
    }

    bool freeRange(uint64_t addr, uint64_t size) {
        if (size == 0ULL || fTotalSize == 0ULL) return false;
        const uint64_t req = amdgpuAlignUp(size, kGpuPageSize);
        if (req == 0ULL) return false;

        if (addr < fBase || (addr - fBase) > fTotalSize || req > fTotalSize - (addr - fBase)) {
            return false;
        }
        const uint64_t end = addr + req;

        uint32_t insertIdx = 0u;
        while (insertIdx < fFreeCount && fFree[insertIdx].offset < addr) {
            // Reject overlap with preceding free range
            if (fFree[insertIdx].offset + fFree[insertIdx].size > addr) {
                return false;
            }
            ++insertIdx;
        }
        // Reject overlap with following free range
        if (insertIdx < fFreeCount && end > fFree[insertIdx].offset) {
            return false;
        }

        const bool mergeLeft =
            (insertIdx > 0u) &&
            (fFree[insertIdx - 1u].offset + fFree[insertIdx - 1u].size == addr);
        const bool mergeRight =
            (insertIdx < fFreeCount) &&
            (end == fFree[insertIdx].offset);

        if (mergeLeft && mergeRight) {
            fFree[insertIdx - 1u].size += req + fFree[insertIdx].size;
            removeSlot(insertIdx);
        } else if (mergeLeft) {
            fFree[insertIdx - 1u].size += req;
        } else if (mergeRight) {
            fFree[insertIdx].offset = addr;
            fFree[insertIdx].size  += req;
        } else {
            if (fFreeCount >= kMaxFreeRanges) {
                return false;
            }
            insertSlot(insertIdx, { addr, req });
        }

        if (fUsedBytes >= req) {
            fUsedBytes -= req;
        } else {
            fUsedBytes = 0ULL;
        }
        return true;
    }

    uint64_t base() const { return fBase; }
    uint64_t totalSize() const { return fTotalSize; }
    uint64_t usedBytes() const { return fUsedBytes; }
    uint32_t freeRangeCount() const { return fFreeCount; }

private:
    uint64_t fBase      = 0ULL;
    uint64_t fTotalSize = 0ULL;
    uint64_t fUsedBytes = 0ULL;
    uint32_t fFreeCount = 0u;
    Range    fFree[kMaxFreeRanges] {};

    void removeSlot(uint32_t idx) {
        for (uint32_t j = idx; j + 1u < fFreeCount; ++j) {
            fFree[j] = fFree[j + 1u];
        }
        --fFreeCount;
    }

    void insertSlot(uint32_t idx, const Range &r) {
        for (uint32_t j = fFreeCount; j > idx; --j) {
            fFree[j] = fFree[j - 1u];
        }
        fFree[idx] = r;
        ++fFreeCount;
    }
};

#endif // AMDGPU_ALLOCATOR_HPP
