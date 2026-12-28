// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <cassert>
#include <cstdio>
#include <cstring>
#include "../kext/Framebuffer/AMDGPUDcnProbe.hpp"

int main() {
    // 1. Parse AMDGPUBringup "IP_DMU_0_0" IORegistry string
    {
        AMDGpuDmuInfo dmu {};
        assert(amdgpuParseDmuPropString("v3.2.0 base0=0x12", &dmu));
        assert(dmu.valid && dmu.major == 3 && dmu.minor == 2 && dmu.revision == 0 && dmu.baseDword == 0x12u);

        const AMDGpuDcnRegProfile *p32 = amdgpuSelectDcnProfile(dmu.major, dmu.minor);
        assert(p32 && p32->gen == kDcnGen32x);

        assert(amdgpuParseDmuPropString("v2.1.0 base0=0x1000", &dmu));
        const AMDGpuDcnRegProfile *p2x = amdgpuSelectDcnProfile(dmu.major, dmu.minor);
        assert(p2x && p2x->gen == kDcnGen2x);

        assert(amdgpuParseDmuPropString("v4.0.1 base0=0x12", &dmu));
        const AMDGpuDcnRegProfile *p40 = amdgpuSelectDcnProfile(dmu.major, dmu.minor);
        assert(p40 && p40->gen == kDcnGen40x);

        // Reject malformed string
        assert(!amdgpuParseDmuPropString("bad-string", &dmu));
        assert(!dmu.valid);
    }

    // 2. Decode synthetic 1920x1080@60Hz (hTotal=2200, vTotal=1125) OTG0 + HUBP0 registers
    {
        // OTG_H_TOTAL = total - 1
        const uint32_t hTotalReg = 2200u - 1u;
        const uint32_t vTotalReg = 1125u - 1u;
        // hBlankEnd = 192, hBlankStart = 2112 => active = 1920
        const uint32_t hBlankReg = (192u << 16) | 2112u;
        // vBlankEnd = 41, vBlankStart = 1121 => active = 1080
        const uint32_t vBlankReg = (41u << 16) | 1121u;
        const uint32_t hSyncReg  = (44u << 16) | 0u;
        const uint32_t vSyncReg  = (5u << 16) | 0u;

        AMDGpuDcnTimingState st {};
        amdgpuDecodeDcnRegs(0x1u, hTotalReg, hBlankReg, hSyncReg,
                            vTotalReg, vBlankReg, vSyncReg,
                            0x00400000u, 0x000000F4u, 0x00000008u, &st);

        assert(st.probed && st.timingValid && st.otgMasterEnabled);
        assert(st.activeWidth == 1920u && st.activeHeight == 1080u);
        assert(st.hTotal == 2200u && st.vTotal == 1125u);
        assert(st.hSyncWidth == 44u && st.vSyncWidth == 5u);
        assert(st.primarySurfaceGpuAddr == 0x000000F400400000ULL);
    }

    // 3. Reject dead-MMIO 0xFFFFFFFF reads cleanly
    {
        AMDGpuDcnTimingState st {};
        amdgpuDecodeDcnRegs(0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                            0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                            0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, &st);
        assert(st.probed && !st.timingValid && !st.otgMasterEnabled);
        assert(st.primarySurfaceGpuAddr == 0ULL);
    }

    // 4. Parse synthetic 128-byte EDID 1.4 Block 0 (1920x1080@60Hz, 148.50 MHz)
    {
        uint8_t edid[128] = {};
        const uint8_t hdr[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
        std::memcpy(edid, hdr, 8);

        // Manufacturer "AMD" -> A=1, M=13, D=4
        const uint16_t mfg = static_cast<uint16_t>((1u << 10) | (13u << 5) | 4u);
        edid[8]  = static_cast<uint8_t>(mfg >> 8);
        edid[9]  = static_cast<uint8_t>(mfg & 0xFFu);
        edid[10] = 0x34u;
        edid[11] = 0x12u;
        edid[18] = 1u;
        edid[19] = 4u;

        // DTD 0 at offset 54: 148.50 MHz (14850 * 10 kHz), 1920+280 x 1080+45
        const uint16_t pixClk = 14850u;
        edid[54] = static_cast<uint8_t>(pixClk & 0xFFu);
        edid[55] = static_cast<uint8_t>(pixClk >> 8);
        edid[56] = static_cast<uint8_t>(1920u & 0xFFu);
        edid[57] = static_cast<uint8_t>(280u & 0xFFu);
        edid[58] = static_cast<uint8_t>(((1920u >> 4) & 0xF0u) | ((280u >> 8) & 0x0Fu));
        edid[59] = static_cast<uint8_t>(1080u & 0xFFu);
        edid[60] = static_cast<uint8_t>(45u & 0xFFu);
        edid[61] = static_cast<uint8_t>(((1080u >> 4) & 0xF0u) | ((45u >> 8) & 0x0Fu));

        // Compute EDID checksum byte 127
        uint8_t sum = 0u;
        for (size_t i = 0; i < 127u; ++i) sum = static_cast<uint8_t>(sum + edid[i]);
        edid[127] = static_cast<uint8_t>(0u - sum);

        AMDGpuEdidSummary parsed {};
        assert(amdgpuParseEdidBlock0(edid, sizeof(edid), &parsed));
        assert(parsed.valid);
        assert(std::strcmp(parsed.manufacturer, "AMD") == 0);
        assert(parsed.productCode == 0x1234u && parsed.edidVersion == 1 && parsed.edidRevision == 4);
        assert(parsed.prefWidth == 1920u && parsed.prefHeight == 1080u);
        assert(parsed.prefHBlank == 280u && parsed.prefVBlank == 45u);
        assert(parsed.prefPixelClockHz == 148500000ULL);
        assert(parsed.prefRefreshHz == 60u);

        // Corrupt checksum must be rejected
        edid[127] ^= 0x01u;
        assert(!amdgpuParseEdidBlock0(edid, sizeof(edid), &parsed));
    }

    std::printf("dcn_probe_test: all assertions passed.\n");
    return 0;
}
