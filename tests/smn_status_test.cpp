// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <cassert>
#include <cstdio>
#include "../kext/Bringup/AMDGPUSmnStatus.hpp"

int main() {
    // 1. Standard RDNA 3 layout (NBIF 4.3, MP0 13.0, MP1 13.0)
    {
        AMDGpuIpDiscoveryResult ip {};
        ip.totalBlocks = 3;
        ip.blocks[0] = { 0, kHwIdNbif, 0, 4,  3, 0, 0, 0, 0, 1, 0, { 0x00000000ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL } };
        ip.blocks[1] = { 0, kHwIdMp0,  0, 13, 0, 0, 0, 0, 0, 1, 0, { 0x00016000ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL } };
        ip.blocks[2] = { 0, kHwIdMp1,  0, 13, 0, 0, 0, 0, 0, 1, 0, { 0x00016000ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL } };

        AMDGpuFwStatusOut fw {};
        amdgpuInitFwStatusLayout(&ip, kAmddgpuFamilyNavi3, 3, &fw);

        assert(fw.pcieIndex2Reg == 0x000Eu);
        assert(fw.pcieData2Reg == 0x000Fu);
        assert(fw.mp0BaseDword == 0x00016000u);
        assert(fw.smnMp1FwFlagsAddr == 0x03B10024u);
        assert(fw.smnMp1PubCtrlAddr == 0x03B10B14u);

        // Simulate healthy UEFI GOP-initialized card
        fw.mp0C2pMsg33   = 0x80000000u;
        fw.mp0C2pMsg35   = 0x80000000u;
        fw.mp0C2pMsg81   = 0x00000042u;
        fw.mp1C2pMsg90   = 0x00000001u;
        fw.smnMp1FwFlags = 0x00000001u;
        fw.smnMp1PubCtrl = 0x00000000u;

        amdgpuDecodeFwStatusFlags(&fw);
        assert((fw.probeFlags & kFwFlagPspBootloaderReady) != 0);
        assert((fw.probeFlags & kFwFlagPspSosAlive) != 0);
        assert((fw.probeFlags & kFwFlagSmuFwInterruptsEn) != 0);
        assert((fw.probeFlags & kFwFlagSmuResponseReady) != 0);
        assert((fw.probeFlags & kFwFlagSmuInReset) == 0);
    }

    // 2. NBIO v7.11 uses 0x800E / 0x800F; Vega (MP1 < 11) uses 0x03B10028
    {
        AMDGpuIpDiscoveryResult ip {};
        ip.totalBlocks = 2;
        ip.blocks[0] = { 0, kHwIdNbif, 0, 7, 11, 0, 0, 0, 0, 1, 0, { 0x00000000ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL } };
        ip.blocks[1] = { 0, kHwIdMp1,  0, 9, 0,  0, 0, 0, 0, 1, 0, { 0x00016000ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL } };

        AMDGpuFwStatusOut fw {};
        amdgpuInitFwStatusLayout(&ip, kAmddgpuFamilyVega, 3, &fw);

        assert(fw.pcieIndex2Reg == 0x800Eu);
        assert(fw.pcieData2Reg == 0x800Fu);
        assert(fw.smnMp1FwFlagsAddr == 0x03B10028u);

        // Unmapped / all-FF reads must never report ready or alive
        amdgpuDecodeFwStatusFlags(&fw);
        assert((fw.probeFlags & (kFwFlagPspBootloaderReady | kFwFlagPspSosAlive |
                                 kFwFlagSmuFwInterruptsEn | kFwFlagSmuResponseReady |
                                 kFwFlagSmuInReset)) == 0);
    }

    std::printf("smn_status_test: all assertions passed.\n");
    return 0;
}