// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_SMN_STATUS_HPP
#define AMDGPU_SMN_STATUS_HPP

#include <stddef.h>
#include <stdint.h>
#include "AMDGPUDeviceTable.hpp"
#include "AMDGPUIPDiscovery.hpp"

// UserClient selector for SMN / PSP / SMU firmware telemetry
static constexpr uint32_t kSelectorGetFwStatus = 7u;

// Family constants used across bring-up headers and host tests
static constexpr uint32_t kFamilyGfx9Apu  = kAmddgpuFamilyVega;
static constexpr uint32_t kFamilyNavi2    = kAmddgpuFamilyNavi2;
static constexpr uint32_t kFamilyRdna3    = kAmddgpuFamilyNavi3;
static constexpr uint32_t kFamilyNavi3    = kAmddgpuFamilyNavi3;
static constexpr uint32_t kFamilyNavi4    = kAmddgpuFamilyNavi4;

// Fallback NBIO base when IP discovery omits an explicit hwId == 3 entry
static constexpr uint32_t kDefaultNbifBaseGfx9Apu = 0x00008000u;
static constexpr uint32_t kDefaultNbifBaseStd     = 0x00000000u;

// NBIO indirect PCI index/data dword offsets (relative to NBIF/NBIO base)
static constexpr uint32_t kNbioPcieIndex2Std  = 0x0000000Eu;
static constexpr uint32_t kNbioPcieData2Std   = 0x0000000Fu;
static constexpr uint32_t kNbioPcieIndex2V711 = 0x0000000Eu;
static constexpr uint32_t kNbioPcieData2V711  = 0x0000000Fu;

// SMN addresses for MP1 / SMU firmware telemetry
static constexpr uint32_t kSmnMp1FwFlagsAddrV9  = 0x03B10028u;
static constexpr uint32_t kSmnMp1FwFlagsAddrV11 = 0x03B10024u;
static constexpr uint32_t kSmnMp1PubCtrlAddr    = 0x03B10B14u;

// PSP / SMU status bitmasks
static constexpr uint32_t kPspBootloaderReadyMask = 1u << 31;
static constexpr uint32_t kPspSosAliveMask        = 1u << 30;
static constexpr uint32_t kMp1FwFlagsIntrEnMask   = 1u << 0;
static constexpr uint32_t kMp1FwFlagsReadyMask    = 1u << 1;
static constexpr uint32_t kMp1FwFlagsResetMask    = 1u << 31;

// Decoded firmware probe flags in AMDGpuFwStatusOut::probeFlags
static constexpr uint32_t kFwFlagPspBootloaderReady = 1u << 0;
static constexpr uint32_t kFwFlagPspSosAlive        = 1u << 1;
static constexpr uint32_t kFwFlagSmuFwInterruptsEn  = 1u << 2;
static constexpr uint32_t kFwFlagSmuResponseReady   = 1u << 3;
static constexpr uint32_t kFwFlagSmuInReset         = 1u << 4;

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
    uint32_t reserved;
};

static inline void amdgpuPopulateFwStatusAddresses(const AMDGpuIpDiscoveryResult *ip,
                                                  uint32_t family,
                                                  AMDGpuFwStatusOut *out) {
    if (!out) return;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));

    uint32_t nbifBase = 0u;
    bool hasNbif = false;

    if (ip) {
        for (uint32_t i = 0u; i < ip->totalBlocks; ++i) {
            const AMDGpuIpBlockOut &b = ip->blocks[i];
            if (b.dieId != 0u || b.instanceNumber != 0u || b.numBaseAddress == 0u) continue;

            if (b.hwId == 3u && !hasNbif) { // NBIO / NBIF
                nbifBase = static_cast<uint32_t>(b.baseAddresses[0]);
                hasNbif = true;
            } else if (b.hwId == 1u) { // MP0 / PSP
                out->mp0BaseDword = static_cast<uint32_t>(b.baseAddresses[0]);
                out->mp0Major = b.major;
                out->mp0Minor = b.minor;
            } else if (b.hwId == 2u) { // MP1 / SMU
                out->mp1BaseDword = static_cast<uint32_t>(b.baseAddresses[0]);
                out->mp1Major = b.major;
                out->mp1Minor = b.minor;
            }
        }
    }

    if (!hasNbif) {
        nbifBase = (family == kFamilyGfx9Apu) ? kDefaultNbifBaseGfx9Apu : kDefaultNbifBaseStd;
    }

    const bool isNbioV711    = (family == kFamilyRdna3 || family == kFamilyNavi4);
    const bool useLegacyV9Smn = (out->mp1Major == 0u && family == kFamilyGfx9Apu);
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
                                            uint32_t family,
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

    const uint32_t pspWord = (out->mp0C2pMsg33 != 0u) ? out->mp0C2pMsg33 : out->mp0C2pMsg35;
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