// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_SMN_STATUS_HPP
#define AMDGPU_SMN_STATUS_HPP

#include <stdint.h>
#include "AMDGPUDeviceTable.hpp"
#include "AMDGPUIPDiscovery.hpp"




// IP discovery hardware block IDs
static constexpr uint32_t kHwIdMp1  = 1u;    // MP1_HWID   (soc15_hw_ip.h)
static constexpr uint32_t kHwIdNbif = 108u;  // NBIF_HWID  (soc15_hw_ip.h)
static constexpr uint32_t kHwIdMp0  = 255u;  // MP0_HWID   (soc15_hw_ip.h)

// Default NBIF MMIO bases when IP discovery omits NBIF
static constexpr uint32_t kDefaultNbifBaseStd     = 0x00000000u;
static constexpr uint32_t kDefaultNbifBaseGfx9Apu = 0x00000000u;

// NBIF PCIe indirect index/data register offsets
static constexpr uint32_t kNbioPcieIndex2Std  = 0x000Eu;
static constexpr uint32_t kNbioPcieData2Std   = 0x000Fu;
static constexpr uint32_t kNbioPcieIndex2V711 = 0x800Eu;
static constexpr uint32_t kNbioPcieData2V711  = 0x800Fu;

// SMN MP1 firmware flag addresses
static constexpr uint32_t kSmnMp1FwFlagsAddrV11 = 0x03B10024u;
static constexpr uint32_t kSmnMp1FwFlagsAddrV9  = 0x03B10028u;
static constexpr uint32_t kSmnMp1PubCtrlAddr    = 0x03B10B14u;

// PSP / MP1 status bitmasks
// Bootloader ready = bit 31 of MP0_SMN_C2PMSG_35 (amdgpu psp_v13_0_wait_for_bootloader)
static constexpr uint32_t kPspBootloaderReadyMask = 0x80000000u;
static constexpr uint32_t kPspSosAliveMask        = 1u << 1;

static constexpr uint32_t kMp1FwFlagsIntrEnMask   = 1u << 0;
static constexpr uint32_t kMp1FwFlagsReadyMask    = 1u << 1;
static constexpr uint32_t kMp1FwFlagsResetMask    = 1u << 31;

// Decoded firmware probe flags in AMDGpuFwStatusOut::probeFlags
static constexpr uint32_t kFwFlagPspBootloaderReady = 1u << 0;
static constexpr uint32_t kFwFlagPspSosAlive        = 1u << 1;
static constexpr uint32_t kFwFlagSmuFwInterruptsEn  = 1u << 2;
static constexpr uint32_t kFwFlagSmuResponseReady   = 1u << 3;
static constexpr uint32_t kFwFlagSmuInReset         = 1u << 4;
static constexpr uint32_t kFwFlagProbed              = 1u << 5;  // stage 3 ran
static constexpr uint32_t kFwFlagMmioAvailable       = 1u << 6;  // BAR5 MMIO was mapped
static constexpr uint32_t kFwFlagSmnSkippedApu       = 1u << 7;  // APU SMN read skipped (boot-arg off)
static constexpr uint32_t kFwFlagSmnAttempted        = 1u << 8;  // SMN reads were attempted

// MP C2PMSG dword offsets from upstream amdgpu asic_reg/mp (mp_11_0_offset.h and
// mp_12_0_0_offset.h, identical for these registers). Verified for those MP versions only.
static constexpr uint32_t kMp0C2pMsg33Offset = 0x0061u;
static constexpr uint32_t kMp0C2pMsg35Offset = 0x0063u;
static constexpr uint32_t kMp0C2pMsg81Offset = 0x0091u;
static constexpr uint32_t kMp1C2pMsg82Offset = 0x0292u;
static constexpr uint32_t kMp1C2pMsg90Offset = 0x029au;

struct AMDGpuFwStatusOut {
    uint32_t probeFlags;
    uint32_t family;
    uint32_t revisionId;
    uint32_t nbifBaseDword;
    uint32_t mp0BaseDword;
    uint32_t mp1BaseDword;
    uint32_t pcieIndex2Reg;
    uint32_t pcieData2Reg;
    uint32_t smnMp1FwFlagsAddr;
    uint32_t smnMp1PubCtrlAddr;
    uint32_t mp0Major;
    uint32_t mp0Minor;
    uint32_t mp1Major;
    uint32_t mp1Minor;
    uint32_t mp0C2pMsg33;
    uint32_t mp0C2pMsg35;
    uint32_t mp0C2pMsg81;
    uint32_t mp1C2pMsg90;
    uint32_t smnMp1FwFlags;
    uint32_t smnMp1PubCtrl;
    uint32_t smuRespReg;
    uint32_t smuStatusCode;
    uint32_t smuArg0;
    uint32_t mp1C2pMsg82;  // was reserved; same size keeps the ABI
};
static_assert(sizeof(AMDGpuFwStatusOut) == 96, "AMDGpuFwStatusOut ABI size mismatch");

static inline void amdgpuPopulateFwStatusAddresses(const AMDGpuIpDiscoveryResult *ip,
                                                  AMDGpuFamily family,
                                                  AMDGpuFwStatusOut *out) {
    if (!out) return;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));

    uint32_t nbifBase  = 0u;
    uint32_t nbifMajor = 0u;
    uint32_t nbifMinor = 0u;
    bool hasNbif = false;

    if (ip) {
        for (uint32_t i = 0u; i < ip->totalBlocks; ++i) {
            const AMDGpuIpBlockOut &b = ip->blocks[i];
            if (b.dieId != 0u || b.instanceNumber != 0u || b.numBaseAddress == 0u) continue;

            if (b.hwId == kHwIdNbif && !hasNbif) { // NBIF
                nbifBase  = static_cast<uint32_t>(b.baseAddresses[0]);
                nbifMajor = b.major;
                nbifMinor = b.minor;
                hasNbif   = true;
            } else if (b.hwId == kHwIdMp0) { // MP0 / PSP
                out->mp0BaseDword = static_cast<uint32_t>(b.baseAddresses[0]);
                out->mp0Major     = b.major;
                out->mp0Minor     = b.minor;
            } else if (b.hwId == kHwIdMp1) { // MP1 / SMU
                out->mp1BaseDword = static_cast<uint32_t>(b.baseAddresses[0]);
                out->mp1Major     = b.major;
                out->mp1Minor     = b.minor;
            }
        }
    }

    if (!hasNbif) {
        nbifBase = (family == kAmddgpuFamilyVega) ? kDefaultNbifBaseGfx9Apu : kDefaultNbifBaseStd;
    }

    const bool isNbioV711 = hasNbif
        ? (nbifMajor == 7u && nbifMinor == 11u)
        : (family == kAmddgpuFamilyNavi3 || family == kAmddgpuFamilyNavi4);
    const bool useLegacyV9Smn = (out->mp1Major != 0u && out->mp1Major < 11u);
    const uint32_t idxOffset  = isNbioV711 ? kNbioPcieIndex2V711 : kNbioPcieIndex2Std;
    const uint32_t dataOffset = isNbioV711 ? kNbioPcieData2V711  : kNbioPcieData2Std;

    out->family            = family;
    out->nbifBaseDword     = nbifBase;
    out->pcieIndex2Reg     = nbifBase + idxOffset;
    out->pcieData2Reg      = nbifBase + dataOffset;
    out->smnMp1FwFlagsAddr = useLegacyV9Smn ? kSmnMp1FwFlagsAddrV9 : kSmnMp1FwFlagsAddrV11;
    out->smnMp1PubCtrlAddr = kSmnMp1PubCtrlAddr;
}

static inline void amdgpuInitFwStatusLayout(const AMDGpuIpDiscoveryResult *ip,
                                            AMDGpuFamily family,
                                            uint32_t revisionId,
                                            AMDGpuFwStatusOut *out) {
    if (!out) return;
    amdgpuPopulateFwStatusAddresses(ip, family, out);
    out->revisionId = revisionId;
}

static inline void amdgpuDecodeFwStatusFlags(AMDGpuFwStatusOut *out) {
    if (!out) return;

    out->probeFlags &= ~(kFwFlagPspBootloaderReady |
                         kFwFlagPspSosAlive |
                         kFwFlagSmuFwInterruptsEn |
                         kFwFlagSmuResponseReady |
                         kFwFlagSmuInReset);

    const uint32_t pspWord = out->mp0C2pMsg35;  // bootloader status register
    if ((pspWord & kPspBootloaderReadyMask) != 0u) {
        out->probeFlags |= kFwFlagPspBootloaderReady;
    }
    if ((pspWord & kPspSosAliveMask) != 0u || out->mp0C2pMsg81 != 0u) {
        out->probeFlags |= kFwFlagPspSosAlive;
    }
    if ((out->smnMp1FwFlags & kMp1FwFlagsIntrEnMask) != 0u) {
        out->probeFlags |= kFwFlagSmuFwInterruptsEn;
    }
    if ((out->smnMp1FwFlags & kMp1FwFlagsReadyMask) != 0u || out->mp1C2pMsg90 != 0u) {
        out->probeFlags |= kFwFlagSmuResponseReady;
    }
    if ((out->smnMp1FwFlags & kMp1FwFlagsResetMask) != 0u || out->smuStatusCode == 0xFFu) {
        out->probeFlags |= kFwFlagSmuInReset;
    }
}

#endif // AMDGPU_SMN_STATUS_HPP