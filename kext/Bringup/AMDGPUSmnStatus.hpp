// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_SMN_STATUS_HPP
#define AMDGPU_SMN_STATUS_HPP

#include <stdint.h>
#include "AMDGPUDeviceTable.hpp"
#include "AMDGPUIPDiscovery.hpp"

static inline bool amdgpuRegValueValid(uint32_t v) {
    return v != 0xFFFFFFFFu;
}

static inline void amdgpuInitFwStatusLayout(const AMDGpuIpDiscoveryResult *ip,
                                            AMDGpuFamily family,
                                            uint32_t activeStage,
                                            AMDGpuFwStatusOut *out) {
    if (!out) return;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));

    out->activeStage   = activeStage;
    out->mp0C2pMsg33   = 0xFFFFFFFFu;
    out->mp0C2pMsg35   = 0xFFFFFFFFu;
    out->mp0C2pMsg81   = 0xFFFFFFFFu;
    out->mp1C2pMsg82   = 0xFFFFFFFFu;
    out->mp1C2pMsg90   = 0xFFFFFFFFu;
    out->smnMp1FwFlags = 0xFFFFFFFFu;
    out->smnMp1PubCtrl = 0xFFFFFFFFu;

    uint32_t nbifBase = 0;
    bool hasNbif = false;

    if (ip) {
        for (uint32_t i = 0; i < ip->totalBlocks; ++i) {
            const AMDGpuIpBlockOut &b = ip->blocks[i];
            if (b.dieId != 0 || b.instanceNumber != 0) continue;

            if (b.hwId == 108 && !hasNbif) { // NBIF / NBIO
                hasNbif        = true;
                out->nbifMajor = b.major;
                out->nbifMinor = b.minor;
                nbifBase       = static_cast<uint32_t>(b.baseAddresses[0]);
            } else if (b.hwId == 255 && out->mp0Major == 0) { // MP0 (PSP)
                out->mp0Major     = b.major;
                out->mp0Minor     = b.minor;
                out->mp0BaseDword = static_cast<uint32_t>(b.baseAddresses[0]);
            } else if (b.hwId == 1 && out->mp1Major == 0) { // MP1 (SMU)
                out->mp1Major     = b.major;
                out->mp1Minor     = b.minor;
                out->mp1BaseDword = static_cast<uint32_t>(b.baseAddresses[0]);
            }
        }
    }

    const bool isNbioV711 = (out->nbifMajor == 7 && out->nbifMinor == 11);
    out->pcieIndex2Reg = nbifBase + (isNbioV711 ? kNbioPcieIndex2V711 : kNbioPcieIndex2Std);
    out->pcieData2Reg  = nbifBase + (isNbioV711 ? kNbioPcieData2V711  : kNbioPcieData2Std);

    const bool useLegacyV9Smn =
        (out->mp1Major > 0 && out->mp1Major < 11) ||
        (out->mp1Major == 0 && family == kFamilyGfx9Apu);

    out->smnMp1FwFlagsAddr = useLegacyV9Smn ? kSmnMp1FwFlagsAddrV9 : kSmnMp1FwFlagsAddrV11;
    out->smnMp1PubCtrlAddr = kSmnMp1PubCtrlAddr;
}

static inline void amdgpuDecodeFwStatusFlags(AMDGpuFwStatusOut *out) {
    if (!out) return;

    // Clear derived status bits before recomputing
    out->probeFlags &= ~(kFwFlagPspBootloaderReady |
                         kFwFlagPspSosAlive |
                         kFwFlagSmuFwInterruptsEn |
                         kFwFlagSmuResponseReady |
                         kFwFlagSmuInReset);

    if (amdgpuRegValueValid(out->mp0C2pMsg35) &&
        (out->mp0C2pMsg35 & kPspBootloaderReadyMask) != 0) {
        out->probeFlags |= kFwFlagPspBootloaderReady;
    }

    if (amdgpuRegValueValid(out->mp0C2pMsg81) && out->mp0C2pMsg81 != 0) {
        out->probeFlags |= kFwFlagPspSosAlive;
    }

    if (amdgpuRegValueValid(out->smnMp1FwFlags) &&
        (out->smnMp1FwFlags & kMp1FwFlagsIntrEnMask) != 0) {
        out->probeFlags |= kFwFlagSmuFwInterruptsEn;
    }

    if (amdgpuRegValueValid(out->mp1C2pMsg90) && out->mp1C2pMsg90 == 1u) {
        out->probeFlags |= kFwFlagSmuResponseReady;
    }

    if (amdgpuRegValueValid(out->smnMp1PubCtrl) &&
        (out->smnMp1PubCtrl & kMp1PubCtrlResetMask) != 0) {
        out->probeFlags |= kFwFlagSmuInReset;
    }
}

#endif // AMDGPU_SMN_STATUS_HPP
