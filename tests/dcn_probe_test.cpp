// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <cassert>
#include <cstdio>
#include <cstring>
#include "../kext/Framebuffer/AMDGPUDcnProbe.hpp"

static void writeDtd(uint8_t *dst,
                     uint16_t pixClk10k,
                     uint32_t hAct, uint32_t hBlank,
                     uint32_t vAct, uint32_t vBlank,
                     uint32_t hOff, uint32_t hPulse,
                     uint32_t vOff, uint32_t vPulse) {
    dst[0]  = static_cast<uint8_t>(pixClk10k & 0xFFu);
    dst[1]  = static_cast<uint8_t>(pixClk10k >> 8);
    dst[2]  = static_cast<uint8_t>(hAct & 0xFFu);
    dst[3]  = static_cast<uint8_t>(hBlank & 0xFFu);
    dst[4]  = static_cast<uint8_t>(((hAct >> 4) & 0xF0u) | ((hBlank >> 8) & 0x0Fu));
    dst[5]  = static_cast<uint8_t>(vAct & 0xFFu);
    dst[6]  = static_cast<uint8_t>(vBlank & 0xFFu);
    dst[7]  = static_cast<uint8_t>(((vAct >> 4) & 0xF0u) | ((vBlank >> 8) & 0x0Fu));
    dst[8]  = static_cast<uint8_t>(hOff & 0xFFu);
    dst[9]  = static_cast<uint8_t>(hPulse & 0xFFu);
    dst[10] = static_cast<uint8_t>(((vOff & 0x0Fu) << 4) | (vPulse & 0x0Fu));
    dst[11] = static_cast<uint8_t>(((hOff >> 2) & 0xC0u) | ((hPulse >> 4) & 0x30u) |
                                   ((vOff >> 2) & 0x0Cu) | ((vPulse >> 4) & 0x03u));
}

static void finalizeBlockChecksum(uint8_t *block128) {
    uint8_t sum = 0u;
    for (size_t i = 0; i < 127u; ++i) sum = static_cast<uint8_t>(sum + block128[i]);
    block128[127] = static_cast<uint8_t>(0u - sum);
}

int main() {
    // 1. Parse AMDGPUBringup "IP_DMU_0_0" IORegistry string
    {
        AMDGpuDmuInfo dmu {};
        assert(amdgpuParseDmuPropString("v3.2.0 base0=0x12", &dmu));
        assert(dmu.valid && dmu.major == 3 && dmu.minor == 2 && dmu.revision == 0 && dmu.baseDword == 0x12u);

        const AMDGpuDcnRegProfile *p32 = amdgpuSelectDcnProfile(dmu.major, dmu.minor);
        assert(p32 && p32->gen == kDcnGen32x && p32->aux0ControlOffset == 0x1F50u);

        assert(amdgpuParseDmuPropString("v2.1.0 base0=0x1000", &dmu));
        const AMDGpuDcnRegProfile *p2x = amdgpuSelectDcnProfile(dmu.major, dmu.minor);
        assert(p2x && p2x->gen == kDcnGen2x);

        assert(amdgpuParseDmuPropString("v4.0.1 base0=0x12", &dmu));
        const AMDGpuDcnRegProfile *p40 = amdgpuSelectDcnProfile(dmu.major, dmu.minor);
        assert(p40 && p40->gen == kDcnGen40x);

        assert(!amdgpuParseDmuPropString("bad-string", &dmu));
        assert(!dmu.valid);
    }

    // 2. Decode synthetic 1920x1080@60Hz OTG0 + HUBP0 registers
    {
        AMDGpuDcnTimingState st {};
        amdgpuDecodeDcnRegs(0x1u, 2200u - 1u, (192u << 16) | 2112u, (44u << 16) | 0u,
                            1125u - 1u, (41u << 16) | 1121u, (5u << 16) | 0u,
                            0x00400000u, 0x000000F4u, 0x00000008u, &st);

        assert(st.probed && st.timingValid && st.otgMasterEnabled);
        assert(st.activeWidth == 1920u && st.activeHeight == 1080u);
        assert(st.primarySurfaceGpuAddr == 0x000000F400400000ULL);
    }

    // 3. Reject dead-MMIO 0xFFFFFFFF reads cleanly
    {
        AMDGpuDcnTimingState st {};
        amdgpuDecodeDcnRegs(0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                            0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                            0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, &st);
        assert(st.probed && !st.timingValid && !st.otgMasterEnabled);
    }

    // 4. Parse 256-byte EDID (Block 0 + CEA-861 Block 1) and build deduplicated multi-mode table
    {
        uint8_t edid[256] = {};
        const uint8_t hdr[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
        std::memcpy(edid, hdr, 8);

        // Manufacturer "AMD", Product 0x1234, EDID 1.4, 1 extension block
        const uint16_t mfg = static_cast<uint16_t>((1u << 10) | (13u << 5) | 4u);
        edid[8]   = static_cast<uint8_t>(mfg >> 8);
        edid[9]   = static_cast<uint8_t>(mfg & 0xFFu);
        edid[10]  = 0x34u;
        edid[11]  = 0x12u;
        edid[18]  = 1u;
        edid[19]  = 4u;
        edid[35]  = 0x20u; // Established: 640x480@60
        edid[36]  = 0x08u; // Established: 1024x768@60
        edid[126] = 1u;    // 1 CEA extension block

        // Standard Timing 0: 1280x720@60 (16:9) -> (1280/8)-31 = 129, aspect=3 (16:9), hz=60+0
        edid[38] = 129u;
        edid[39] = static_cast<uint8_t>((3u << 6) | 0u);
        for (size_t i = 1; i < 8u; ++i) {
            edid[38u + i * 2u] = 0x01u;
            edid[39u + i * 2u] = 0x01u;
        }

        // Block 0 DTD 0: 1920x1080@60 (matches GOP -> should merge detailed timing into Mode 1)
        writeDtd(edid + 54, 14850u, 1920u, 280u, 1080u, 45u, 88u, 44u, 4u, 5u);
        // Block 0 DTD 1: 2560x1440@60 (241.50 MHz, 2560+160 x 1440+41)
        writeDtd(edid + 72, 24150u, 2560u, 160u, 1440u, 41u, 48u, 32u, 3u, 5u);
        finalizeBlockChecksum(edid);

        // Block 1 CEA-861 extension: DTD at offset 4 -> 3840x2160@60 (594.00 MHz, 3840+560 x 2160+90)
        edid[128] = 0x02u; // CEA-861 tag
        edid[129] = 0x03u; // rev 3
        edid[130] = 4u;    // DTD start offset
        writeDtd(edid + 128 + 4, 59400u, 3840u, 560u, 2160u, 90u, 176u, 88u, 8u, 10u);
        finalizeBlockChecksum(edid + 128);

        AMDGpuEdidSummary summary {};
        assert(amdgpuParseEdidBlock0(edid, sizeof(edid), &summary));
        assert(summary.valid && summary.extensionCount == 1u);
        assert(std::strcmp(summary.manufacturer, "AMD") == 0);
        assert(summary.prefWidth == 1920u && summary.prefHeight == 1080u && summary.prefRefreshHz == 60u);

        AMDGpuModeTable table {};
        amdgpuBuildModeTable(1920u, 1080u, 1920u * 4u, 60u, nullptr, edid, sizeof(edid), &table);

        // Expect: Mode 1 (1920x1080@60 merged with DTD0), 2560x1440@60, 3840x2160@60, 1280x720@60, 1024x768@60, 640x480@60
        assert(table.count == 6u);
        assert(table.modes[0].modeId == 1u && table.modes[0].isSafeGopMode && table.modes[0].isPreferred);
        assert(table.modes[0].hasDetailedTiming && table.modes[0].pixelClockHz == 148500000ULL);
        assert(table.modes[0].hSyncOffset == 88u && table.modes[0].hSyncPulse == 44u);

        assert(table.modes[1].width == 2560u && table.modes[1].height == 1440u && table.modes[1].hasDetailedTiming);
        assert(table.modes[2].width == 3840u && table.modes[2].height == 2160u && table.modes[2].source == kModeSourceEdidCeaDtd);
        assert(table.modes[3].width == 1280u && table.modes[3].height == 720u && table.modes[3].source == kModeSourceEdidStd);
        assert(table.modes[4].width == 1024u && table.modes[4].height == 768u && table.modes[4].source == kModeSourceEdidEst);
        assert(table.modes[5].width == 640u && table.modes[5].height == 480u && table.modes[5].source == kModeSourceEdidEst);

        // Corrupt checksum must fall back cleanly to GOP-only 1-mode table
        edid[127] ^= 0x01u;
        AMDGpuModeTable fallback {};
        amdgpuBuildModeTable(1920u, 1080u, 1920u * 4u, 60u, nullptr, edid, sizeof(edid), &fallback);
        assert(fallback.count == 1u && fallback.modes[0].isSafeGopMode);
    }

    std::printf("dcn_probe_test: all assertions passed.\n");
    return 0;
}