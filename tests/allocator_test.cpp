// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <cassert>
#include <cstdio>
#include "../kext/Bringup/AMDGPUAllocator.hpp"

int main() {
    // 1. Safe VRAM carveout tests (standard 16 GiB, small 512 MiB APU, tiny 16 MiB)
    {
        uint64_t start = 0, size = 0;
        amdgpuComputeSafeVramArena(16ULL * 1024ULL * 1024ULL * 1024ULL, &start, &size);
        assert(start == 64ULL * 1024ULL * 1024ULL);
        assert(size == (16ULL * 1024ULL - 96ULL) * 1024ULL * 1024ULL);

        amdgpuComputeSafeVramArena(64ULL * 1024ULL * 1024ULL, &start, &size);
        assert(start == 16ULL * 1024ULL * 1024ULL);
        assert(size == 40ULL * 1024ULL * 1024ULL);

        amdgpuComputeSafeVramArena(16ULL * 1024ULL * 1024ULL, &start, &size);
        assert(start == 0ULL && size == 0ULL);
    }

    // 2. Range allocator: alloc, alignment, split, coalesce, double-free rejection, OOM
    {
        AMDGpuRangeAllocator alloc;
        const uint64_t base = 0x100000000ULL;
        const uint64_t cap  = 1ULL * 1024ULL * 1024ULL; // 1 MiB
        alloc.init(base, cap);

        uint64_t a = 0, b = 0, c = 0;
        assert(alloc.alloc(4096ULL, 4096ULL, &a));
        assert(a == base);

        // Request 64 KiB aligned to 64 KiB -> forces prefix split
        assert(alloc.alloc(65536ULL, 65536ULL, &b));
        assert((b % 65536ULL) == 0ULL);
        assert(b == base + 65536ULL);
        assert(alloc.freeRangeCount() == 2u);

        // Fill prefix gap (60 KiB)
        assert(alloc.alloc(61440ULL, 4096ULL, &c));
        assert(c == base + 4096ULL);
        assert(alloc.freeRangeCount() == 1u);
        assert(alloc.usedBytes() == 4096ULL + 61440ULL + 65536ULL);

        // Double-free and out-of-bounds free must be rejected
        assert(!alloc.freeRange(base - 4096ULL, 4096ULL));
        assert(alloc.freeRange(b, 65536ULL));
        assert(!alloc.freeRange(b, 65536ULL)); // double free

        // Free remaining blocks and verify full coalescing back to 1 contiguous free range
        assert(alloc.freeRange(a, 4096ULL));
        assert(alloc.freeRange(c, 61440ULL));
        assert(alloc.usedBytes() == 0ULL);
        assert(alloc.freeRangeCount() == 1u);

        // Entire 1 MiB must be allocatable again in a single call
        uint64_t full = 0;
        assert(alloc.alloc(cap, 4096ULL, &full));
        assert(full == base);
        assert(!alloc.alloc(4096ULL, 4096ULL, &a)); // OOM
    }

    // 3. AMD GART 64-bit PTE encoding (GFX9 vs RDNA)
    {
        const uint64_t phys = 0x0000000234567000ULL;
        const uint64_t pteVega = amdgpuEncodeGartPte(phys, kAmddgpuFamilyVega);
        const uint64_t pteRdna = amdgpuEncodeGartPte(phys, kAmddgpuFamilyNavi3);

        assert((pteVega & kAmdgpuPtePhysAddrMask) == phys);
        assert((pteVega & kAmdgpuPteValid) != 0ULL);
        assert((pteVega & kAmdgpuPteSystem) != 0ULL);
        assert((pteVega & kAmdgpuPteMtypeVg10Uc) == kAmdgpuPteMtypeVg10Uc);

        assert((pteRdna & kAmdgpuPtePhysAddrMask) == phys);
        assert((pteRdna & kAmdgpuPteMtypeNv10Uc) == kAmdgpuPteMtypeNv10Uc);
        assert(pteVega != pteRdna);
    }

    std::printf("allocator_test: all assertions passed.\n");
    return 0;
}
