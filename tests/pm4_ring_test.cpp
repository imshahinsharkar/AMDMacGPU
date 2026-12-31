// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <cassert>
#include <cstdio>
#include <vector>
#include "../kext/Bringup/AMDGPUPm4Ring.hpp"

int main() {
    // 1. Verify PM4 Type-3 packet header encodings
    {
        assert(amdgpuPm4Packet3(kPm4OpNop, 0x3FFFu) == kPm4NopPacket);
        assert(kPm4NopPacket == 0xFFFF1000u);
        assert(amdgpuPm4Packet3(kPm4OpIndirectBuffer, 2u) == 0xC0023F00u);
        assert(amdgpuPm4Packet3(kPm4OpWriteData, 4u) == 0xC0043700u);
        assert(amdgpuPm4Packet3(kPm4OpReleaseMem, 6u) == 0xC0064900u);
    }

    // 2. Reject invalid ring geometry
    {
        std::vector<uint32_t> ringBuf(256, 0u);
        uint64_t wbBuf[4] = {};
        AMDGpuPm4Ring ring;

        assert(!ring.init(ringBuf.data(), 200u, 0x100000000ULL, wbBuf, 0x100010000ULL, 0x60u)); // non-pow2
        assert(!ring.init(ringBuf.data(), 128u, 0x100000000ULL, wbBuf, 0x100010000ULL, 0x60u)); // too small
        assert(!ring.init(ringBuf.data(), 256u, 0x100000002ULL, wbBuf, 0x100010000ULL, 0x60u)); // unaligned
    }

    // 3. Emit IB + WRITE_DATA fence + 8-dword alignment and verify exact ring dwords
    {
        std::vector<uint32_t> ringBuf(256, 0xDEADBEEFu);
        uint64_t wbBuf[4] = { 99, 99, 99, 99 };
        AMDGpuPm4Ring ring;

        const uint64_t ringGpu = 0x0000000100000000ULL;
        const uint64_t wbGpu   = 0x0000000100010000ULL;
        const uint64_t ibGpu   = 0x0000000100020000ULL;
        const uint32_t dbOff   = amdgpuDefaultGfxDoorbellDwordOffset(kAmddgpuFamilyNavi3);

        assert(dbOff == 0x0060u);
        assert(ring.init(ringBuf.data(), 256u, ringGpu, wbBuf, wbGpu, dbOff));
        assert(wbBuf[kWbSlotFence] == 0ULL && wbBuf[kWbSlotRptr] == 0ULL && wbBuf[kWbSlotWptr] == 0ULL);

        // Reject unaligned or zero-length IB
        assert(!ring.emitIndirectBuffer(ibGpu + 2ULL, 4u));
        assert(!ring.emitIndirectBuffer(ibGpu, 0u));

        const uint64_t seq1 = ring.allocateFenceSeq();
        assert(seq1 == 1ULL);
        assert(ring.emitIndirectBuffer(ibGpu, 16u, 0u)); // 4 dwords (0..3)
        assert(ring.emitFenceWriteData64(seq1));          // 6 dwords (4..9)
        const uint32_t pad = ring.padToAlign(kPm4RingAlignDwords); // 6 dwords (10..15)
        assert(pad == 6u);
        assert(ring.wptr() == 16ULL);

        // Check IB packet
        assert(ringBuf[0] == 0xC0023F00u);
        assert(ringBuf[1] == 0x00020000u);
        assert(ringBuf[2] == 0x00000001u);
        assert(ringBuf[3] == 16u);

        // Check WRITE_DATA fence packet
        assert(ringBuf[4] == 0xC0043700u);
        assert(ringBuf[5] == kPm4WriteDataCtrlFence);
        assert(ringBuf[6] == 0x00010000u);
        assert(ringBuf[7] == 0x00000001u);
        assert(ringBuf[8] == 1u);
        assert(ringBuf[9] == 0u);

        // Check multi-dword NOP padding (6 dwords => countMinusOne = 4)
        assert(ringBuf[10] == amdgpuPm4Packet3(kPm4OpNop, 4u));
        for (size_t i = 11; i < 16; ++i) {
            assert(ringBuf[i] == 0u);
        }

        ring.completeDryRun(seq1);
        assert(ring.readCompletedFence() == 1ULL);
        assert(ring.readRptr() == 16ULL);
        assert(wbBuf[kWbSlotWptr] == 16ULL);
    }

    // 4. Circular wrap-around test across end of 256-dword ring with RELEASE_MEM
    {
        std::vector<uint32_t> ringBuf(256, 0u);
        uint64_t wbBuf[4] = {};
        AMDGpuPm4Ring ring;

        assert(ring.init(ringBuf.data(), 256u, 0x100000000ULL, wbBuf, 0x100010000ULL, 0x40u));

        // Advance wptr to 253 (3 dwords before wrap)
        assert(ring.emitNop(253u) == 253u);
        assert(ring.wptr() == 253ULL);

        // Emit 8-dword RELEASE_MEM: writes indices 253, 254, 255, 0, 1, 2, 3, 4
        const uint64_t seq = 0x000000020000002AULL;
        assert(ring.emitFenceReleaseMem64(seq));
        assert(ring.wptr() == 261ULL);

        assert(ringBuf[253] == 0xC0064900u);
        assert(ringBuf[254] == kPm4ReleaseMemEventCtrl);
        assert(ringBuf[255] == kPm4ReleaseMemDataSel64Bit);
        assert(ringBuf[0] == 0x00010000u);
        assert(ringBuf[1] == 0x00000001u);
        assert(ringBuf[2] == 0x0000002Au);
        assert(ringBuf[3] == 0x00000002u);
        assert(ringBuf[4] == 0u);

        // Pad 3 dwords (indices 5, 6, 7) to hit 264 (multiple of 8)
        assert(ring.padToAlign(kPm4RingAlignDwords) == 3u);
        assert(ring.wptr() == 264ULL);
    }

    std::printf("pm4_ring_test: all assertions passed.\n");
    return 0;
}
