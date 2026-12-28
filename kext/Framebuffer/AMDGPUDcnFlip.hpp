// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_DCN_FLIP_HPP
#define AMDGPU_DCN_FLIP_HPP

#include <stddef.h>
#include <stdint.h>
#include "AMDGPUDcnProbe.hpp"

// HUBP0 primary surface alignment & 48-bit GPU MC address bounds
static constexpr uint64_t kHubpSurfAddrAlignBytes   = 256ULL;
static constexpr uint64_t kHubpSurfAddrLowMask      = 0xFFFFFF00ULL;
static constexpr uint32_t kHubpSurfAddrHighMask     = 0x0000FFFFu;
static constexpr uint64_t kDcnMaxMcSurfaceAddr      = 0x0000FFFFFFFFFFFFULL;
static constexpr uint32_t kHubpPitchAlignBytes      = 256u;

// OTG0 timing register 14-bit field limit
static constexpr uint32_t kOtgFieldMax14Bit         = 0x3FFFu;

// Nominal DCN control register bit masks (verify against target ASIC dcn_*_sh_mask.h
// before enabling live hardware writes via amdgpu_fb_dcn_flip_enable / amdgpu_fb_dcn_modeset).
static constexpr uint32_t kOtgMasterUpdateLockMask  = 1u << 0; // OTG0_OTG_MASTER_UPDATE_LOCK
static constexpr uint32_t kHubpFlipTypeImmediate    = 1u << 0; // 0 = vsync-aligned, 1 = immediate
static constexpr uint32_t kHubpFlipPendingMask      = 1u << 1; // SURFACE_UPDATE_PENDING (RO)

// Bounded flip completion poll (400 * 100 us = 40 ms > 30 Hz frame period)
static constexpr uint32_t kDcnFlipPollMaxIters      = 400u;
static constexpr uint32_t kDcnFlipPollDelayUs       = 100u;

enum AMDGpuDcnFlipStatus : int32_t {
    kDcnFlipOk              = 0,
    kDcnFlipOkDryRun        = 1,
    kDcnFlipErrInvalidArg   = -1,
    kDcnFlipErrUnaligned    = -2,
    kDcnFlipErrOutOfBounds  = -3,
    kDcnFlipErrInvalidMode  = -4,
    kDcnFlipErrDeadMmio     = -5,
    kDcnFlipErrBusy         = -6,
    kDcnFlipErrTimeout      = -7,
    kDcnFlipErrVerifyFailed = -8,
};

struct AMDGpuDcnMmioOps {
    void *ctx;
    uint32_t (*read32)(void *ctx, uint32_t dwordReg);
    void (*write32)(void *ctx, uint32_t dwordReg, uint32_t value);
    void (*delayUs)(void *ctx, uint32_t microseconds);
};

struct AMDGpuDcnFlipRegs {
    uint32_t otg0Control;
    uint32_t otg0HTotal;
    uint32_t otg0HBlankStartEnd;
    uint32_t otg0HSyncA;
    uint32_t otg0VTotal;
    uint32_t otg0VBlankStartEnd;
    uint32_t otg0VSyncA;
    uint32_t otg0MasterUpdateLock;
    uint32_t otg0BlankControl;
    uint32_t hubp0SurfAddrLow;
    uint32_t hubp0SurfAddrHigh;
    uint32_t hubp0FlipControl;
};

struct AMDGpuCrtcTimingPlan {
    bool     valid;
    uint32_t modeId;
    uint32_t activeWidth;
    uint32_t activeHeight;
    uint32_t refreshHz;
    uint32_t hTotal;
    uint32_t vTotal;
    uint32_t hBlankStart;
    uint32_t hBlankEnd;
    uint32_t vBlankStart;
    uint32_t vBlankEnd;
    uint64_t targetPixelClockHz;
    uint32_t regHTotal;
    uint32_t regHBlankStartEnd;
    uint32_t regHSyncA;
    uint32_t regVTotal;
    uint32_t regVBlankStartEnd;
    uint32_t regVSyncA;
};

struct AMDGpuFlipRequest {
    uint64_t surfaceGpuAddr;
    uint32_t pitchBytes;
    uint32_t width;
    uint32_t height;
    bool     immediate;
    bool     dryRun;
    bool     hasApertureBounds;
    uint64_t apertureBase;
    uint64_t apertureSize;
};

struct AMDGpuFlipResult {
    AMDGpuDcnFlipStatus status;
    bool                wroteHardware;
    uint32_t            addrLow;
    uint32_t            addrHigh;
    uint32_t            flipControlWritten;
    uint32_t            pollIterations;
    uint64_t            surfaceGpuAddr;
};

struct AMDGpuDcnFlipState {
    uint32_t             dryRunFlipCount;
    uint32_t             hwFlipCount;
    uint32_t             dryRunModesetCount;
    uint32_t             hwModesetCount;
    int32_t              lastFlipStatus;
    int32_t              lastModesetStatus;
    uint64_t             lastFlipSurfaceAddr;
    AMDGpuCrtcTimingPlan lastStagedPlan;
};

static inline void amdgpuResetDcnFlipState(AMDGpuDcnFlipState *state) {
    if (!state) return;
    state->dryRunFlipCount     = 0u;
    state->hwFlipCount         = 0u;
    state->dryRunModesetCount  = 0u;
    state->hwModesetCount      = 0u;
    state->lastFlipStatus      = kDcnFlipOkDryRun;
    state->lastModesetStatus   = kDcnFlipOkDryRun;
    state->lastFlipSurfaceAddr = 0ULL;
    state->lastStagedPlan      = {};
}

static inline const char *amdgpuDcnFlipStatusName(int32_t status) {
    switch (status) {
        case kDcnFlipOk:              return "ok-hw";
        case kDcnFlipOkDryRun:        return "ok-dry-run";
        case kDcnFlipErrInvalidArg:   return "err-invalid-arg";
        case kDcnFlipErrUnaligned:    return "err-unaligned";
        case kDcnFlipErrOutOfBounds:  return "err-out-of-bounds";
        case kDcnFlipErrInvalidMode:  return "err-invalid-mode";
        case kDcnFlipErrDeadMmio:     return "err-dead-mmio";
        case kDcnFlipErrBusy:         return "err-busy";
        case kDcnFlipErrTimeout:      return "err-timeout";
        case kDcnFlipErrVerifyFailed: return "err-verify-failed";
        default:                      return "err-unknown";
    }
}

static inline bool amdgpuResolveDcnFlipRegs(const AMDGpuDcnRegProfile *profile,
                                            uint32_t dmuBaseDword,
                                            bool hasLockOverride,
                                            uint32_t lockOffsetOverride,
                                            bool hasFlipOverride,
                                            uint32_t flipOffsetOverride,
                                            AMDGpuDcnFlipRegs *out) {
    if (!profile || !out) return false;
    out->otg0Control          = dmuBaseDword + profile->otg0Control;
    out->otg0HTotal           = dmuBaseDword + profile->otg0HTotal;
    out->otg0HBlankStartEnd   = dmuBaseDword + profile->otg0HBlankStartEnd;
    out->otg0HSyncA           = dmuBaseDword + profile->otg0HSyncA;
    out->otg0VTotal           = dmuBaseDword + profile->otg0VTotal;
    out->otg0VBlankStartEnd   = dmuBaseDword + profile->otg0VBlankStartEnd;
    out->otg0VSyncA           = dmuBaseDword + profile->otg0VSyncA;
    out->otg0MasterUpdateLock = dmuBaseDword + (hasLockOverride ? lockOffsetOverride : profile->otg0MasterUpdateLock);
    out->otg0BlankControl     = dmuBaseDword + profile->otg0BlankControl;
    out->hubp0SurfAddrLow     = dmuBaseDword + profile->hubp0SurfAddrLow;
    out->hubp0SurfAddrHigh    = dmuBaseDword + profile->hubp0SurfAddrHigh;
    out->hubp0FlipControl     = dmuBaseDword + (hasFlipOverride ? flipOffsetOverride : profile->hubp0FlipControl);
    return true;
}

// Encodes an AMDGpuDisplayMode into OTG0 register words that round-trip with amdgpuDecodeDcnRegs().
static inline AMDGpuDcnFlipStatus amdgpuBuildCrtcTimingPlan(const AMDGpuDisplayMode *mode,
                                                            AMDGpuCrtcTimingPlan *out) {
    if (!mode || !out) return kDcnFlipErrInvalidArg;
    *out = {};

    if (!mode->hasDetailedTiming || mode->pixelClockHz == 0ULL) {
        return kDcnFlipErrInvalidMode;
    }
    if (mode->width < 320u || mode->width > 7680u ||
        mode->height < 200u || mode->height > 4320u ||
        mode->hBlank == 0u || mode->vBlank == 0u) {
        return kDcnFlipErrInvalidMode;
    }
    if (mode->hSyncOffset > mode->hBlank || mode->hSyncPulse > (mode->hBlank - mode->hSyncOffset)) {
        return kDcnFlipErrInvalidMode;
    }
    if (mode->vSyncOffset > mode->vBlank || mode->vSyncPulse > (mode->vBlank - mode->vSyncOffset)) {
        return kDcnFlipErrInvalidMode;
    }

    const uint32_t hTotal      = mode->width + mode->hBlank;
    const uint32_t vTotal      = mode->height + mode->vBlank;
    const uint32_t hBlankEnd   = mode->hBlank - mode->hSyncOffset;
    const uint32_t hBlankStart = hBlankEnd + mode->width;
    const uint32_t vBlankEnd   = mode->vBlank - mode->vSyncOffset;
    const uint32_t vBlankStart = vBlankEnd + mode->height;

    if (hTotal == 0u || vTotal == 0u ||
        (hTotal - 1u) > kOtgFieldMax14Bit || (vTotal - 1u) > kOtgFieldMax14Bit ||
        hBlankStart > kOtgFieldMax14Bit || hBlankEnd > kOtgFieldMax14Bit ||
        vBlankStart > kOtgFieldMax14Bit || vBlankEnd > kOtgFieldMax14Bit ||
        mode->hSyncPulse > kOtgFieldMax14Bit || mode->vSyncPulse > kOtgFieldMax14Bit ||
        hBlankStart >= hTotal || vBlankStart >= vTotal) {
        return kDcnFlipErrInvalidMode;
    }

    out->valid              = true;
    out->modeId             = mode->modeId;
    out->activeWidth        = mode->width;
    out->activeHeight       = mode->height;
    out->refreshHz          = mode->refreshHz;
    out->hTotal             = hTotal;
    out->vTotal             = vTotal;
    out->hBlankStart        = hBlankStart;
    out->hBlankEnd          = hBlankEnd;
    out->vBlankStart        = vBlankStart;
    out->vBlankEnd          = vBlankEnd;
    out->targetPixelClockHz = mode->pixelClockHz;
    out->regHTotal          = hTotal - 1u;
    out->regHBlankStartEnd  = (hBlankEnd << 16) | hBlankStart;
    out->regHSyncA          = (mode->hSyncPulse << 16) | 0u;
    out->regVTotal          = vTotal - 1u;
    out->regVBlankStartEnd  = (vBlankEnd << 16) | vBlankStart;
    out->regVSyncA          = (mode->vSyncPulse << 16) | 0u;
    return kDcnFlipOk;
}

// Stages OTG0 CRTC timing registers (dry-run by default; live writes require dryRun = false).
// Note: does not reprogram DCCG pixel clocks or DP/HDMI PHY link rates.
static inline AMDGpuDcnFlipStatus amdgpuStageCrtcTiming(const AMDGpuDcnMmioOps *ops,
                                                        const AMDGpuDcnFlipRegs *regs,
                                                        const AMDGpuCrtcTimingPlan *plan,
                                                        bool dryRun,
                                                        AMDGpuDcnFlipState *state) {
    if (!plan || !plan->valid) {
        if (state) state->lastModesetStatus = kDcnFlipErrInvalidMode;
        return kDcnFlipErrInvalidMode;
    }

    if (state) {
        state->lastStagedPlan = *plan;
    }

    if (dryRun) {
        if (state) {
            ++state->dryRunModesetCount;
            state->lastModesetStatus = kDcnFlipOkDryRun;
        }
        return kDcnFlipOkDryRun;
    }

    if (!ops || !ops->read32 || !ops->write32 || !regs) {
        if (state) state->lastModesetStatus = kDcnFlipErrInvalidArg;
        return kDcnFlipErrInvalidArg;
    }

    const uint32_t otgCtrl = ops->read32(ops->ctx, regs->otg0Control);
    const uint32_t lockVal = ops->read32(ops->ctx, regs->otg0MasterUpdateLock);
    if (otgCtrl == 0xFFFFFFFFu || lockVal == 0xFFFFFFFFu) {
        if (state) state->lastModesetStatus = kDcnFlipErrDeadMmio;
        return kDcnFlipErrDeadMmio;
    }

    // Acquire double-buffered OTG0 master update lock before touching timing registers
    ops->write32(ops->ctx, regs->otg0MasterUpdateLock, lockVal | kOtgMasterUpdateLockMask);

    ops->write32(ops->ctx, regs->otg0HTotal, plan->regHTotal);
    ops->write32(ops->ctx, regs->otg0HBlankStartEnd, plan->regHBlankStartEnd);
    ops->write32(ops->ctx, regs->otg0HSyncA, plan->regHSyncA);
    ops->write32(ops->ctx, regs->otg0VTotal, plan->regVTotal);
    ops->write32(ops->ctx, regs->otg0VBlankStartEnd, plan->regVBlankStartEnd);
    ops->write32(ops->ctx, regs->otg0VSyncA, plan->regVSyncA);

    // Always release master update lock before returning or verifying readback
    ops->write32(ops->ctx, regs->otg0MasterUpdateLock, lockVal & ~kOtgMasterUpdateLockMask);

    const uint32_t rbHTotal = ops->read32(ops->ctx, regs->otg0HTotal);
    const uint32_t rbVTotal = ops->read32(ops->ctx, regs->otg0VTotal);
    if (rbHTotal == 0xFFFFFFFFu || rbVTotal == 0xFFFFFFFFu) {
        if (state) state->lastModesetStatus = kDcnFlipErrDeadMmio;
        return kDcnFlipErrDeadMmio;
    }
    if ((rbHTotal & kOtgFieldMax14Bit) != plan->regHTotal ||
        (rbVTotal & kOtgFieldMax14Bit) != plan->regVTotal) {
        if (state) state->lastModesetStatus = kDcnFlipErrVerifyFailed;
        return kDcnFlipErrVerifyFailed;
    }

    if (state) {
        ++state->hwModesetCount;
        state->lastModesetStatus = kDcnFlipOk;
    }
    return kDcnFlipOk;
}

// Validates and performs (or dry-run stages) a HUBP0 primary surface page flip.
// Writes HIGH dword before LOW dword under OTG0_MASTER_UPDATE_LOCK so hardware latches cleanly.
static inline AMDGpuDcnFlipStatus amdgpuFlipPrimarySurface(const AMDGpuDcnMmioOps *ops,
                                                           const AMDGpuDcnFlipRegs *regs,
                                                           const AMDGpuFlipRequest *req,
                                                           AMDGpuFlipResult *out,
                                                           AMDGpuDcnFlipState *state) {
    if (out) {
        *out = {};
        out->status = kDcnFlipErrInvalidArg;
    }
    if (!req) {
        if (state) state->lastFlipStatus = kDcnFlipErrInvalidArg;
        return kDcnFlipErrInvalidArg;
    }

    if (req->surfaceGpuAddr == 0ULL || req->surfaceGpuAddr > kDcnMaxMcSurfaceAddr) {
        if (out) out->status = kDcnFlipErrOutOfBounds;
        if (state) state->lastFlipStatus = kDcnFlipErrOutOfBounds;
        return kDcnFlipErrOutOfBounds;
    }
    if ((req->surfaceGpuAddr & (kHubpSurfAddrAlignBytes - 1ULL)) != 0ULL) {
        if (out) out->status = kDcnFlipErrUnaligned;
        if (state) state->lastFlipStatus = kDcnFlipErrUnaligned;
        return kDcnFlipErrUnaligned;
    }

    if (req->pitchBytes != 0u) {
        if ((req->pitchBytes & (kHubpPitchAlignBytes - 1u)) != 0u) {
            if (out) out->status = kDcnFlipErrUnaligned;
            if (state) state->lastFlipStatus = kDcnFlipErrUnaligned;
            return kDcnFlipErrUnaligned;
        }
        if (req->width != 0u && req->width <= (UINT32_MAX / 4u) &&
            req->pitchBytes < (req->width * 4u)) {
            if (out) out->status = kDcnFlipErrInvalidArg;
            if (state) state->lastFlipStatus = kDcnFlipErrInvalidArg;
            return kDcnFlipErrInvalidArg;
        }
    }

    if (req->hasApertureBounds && req->apertureSize > 0ULL) {
        const uint64_t rowBytes = (req->pitchBytes != 0u)
            ? static_cast<uint64_t>(req->pitchBytes)
            : static_cast<uint64_t>(req->width) * 4ULL;
        uint64_t surfaceSpan = kHubpSurfAddrAlignBytes;
        if (req->height > 0u && rowBytes > 0ULL) {
            if (rowBytes > UINT64_MAX / static_cast<uint64_t>(req->height)) {
                if (out) out->status = kDcnFlipErrOutOfBounds;
                if (state) state->lastFlipStatus = kDcnFlipErrOutOfBounds;
                return kDcnFlipErrOutOfBounds;
            }
            surfaceSpan = rowBytes * static_cast<uint64_t>(req->height);
        }

        if (req->surfaceGpuAddr < req->apertureBase ||
            (req->surfaceGpuAddr - req->apertureBase) > req->apertureSize ||
            surfaceSpan > req->apertureSize - (req->surfaceGpuAddr - req->apertureBase)) {
            if (out) out->status = kDcnFlipErrOutOfBounds;
            if (state) state->lastFlipStatus = kDcnFlipErrOutOfBounds;
            return kDcnFlipErrOutOfBounds;
        }
    }

    const uint32_t addrLo = static_cast<uint32_t>(req->surfaceGpuAddr & kHubpSurfAddrLowMask);
    const uint32_t addrHi = static_cast<uint32_t>((req->surfaceGpuAddr >> 32) & kHubpSurfAddrHighMask);
    const uint32_t flipCtrlDesiredBit = req->immediate ? kHubpFlipTypeImmediate : 0u;

    if (out) {
        out->addrLow            = addrLo;
        out->addrHigh           = addrHi;
        out->flipControlWritten = flipCtrlDesiredBit;
        out->surfaceGpuAddr     = req->surfaceGpuAddr;
    }

    if (req->dryRun) {
        if (out) {
            out->status        = kDcnFlipOkDryRun;
            out->wroteHardware = false;
        }
        if (state) {
            ++state->dryRunFlipCount;
            state->lastFlipStatus      = kDcnFlipOkDryRun;
            state->lastFlipSurfaceAddr = req->surfaceGpuAddr;
        }
        return kDcnFlipOkDryRun;
    }

    if (!ops || !ops->read32 || !ops->write32 || !regs) {
        if (out) out->status = kDcnFlipErrInvalidArg;
        if (state) state->lastFlipStatus = kDcnFlipErrInvalidArg;
        return kDcnFlipErrInvalidArg;
    }

    const uint32_t curFlipCtrl = ops->read32(ops->ctx, regs->hubp0FlipControl);
    const uint32_t lockVal     = ops->read32(ops->ctx, regs->otg0MasterUpdateLock);
    if (curFlipCtrl == 0xFFFFFFFFu || lockVal == 0xFFFFFFFFu) {
        if (out) out->status = kDcnFlipErrDeadMmio;
        if (state) state->lastFlipStatus = kDcnFlipErrDeadMmio;
        return kDcnFlipErrDeadMmio;
    }

    // Never overwrite a flip that hardware has not yet latched
    if ((curFlipCtrl & kHubpFlipPendingMask) != 0u) {
        if (out) out->status = kDcnFlipErrBusy;
        if (state) state->lastFlipStatus = kDcnFlipErrBusy;
        return kDcnFlipErrBusy;
    }

    const uint32_t nextFlipCtrl = (curFlipCtrl & ~kHubpFlipTypeImmediate) | flipCtrlDesiredBit;
    if (out) {
        out->flipControlWritten = nextFlipCtrl;
    }

    // Acquire lock -> flip mode -> HIGH address -> LOW address (triggers latch) -> unlock
    ops->write32(ops->ctx, regs->otg0MasterUpdateLock, lockVal | kOtgMasterUpdateLockMask);
    ops->write32(ops->ctx, regs->hubp0FlipControl, nextFlipCtrl);
    ops->write32(ops->ctx, regs->hubp0SurfAddrHigh, addrHi);
    ops->write32(ops->ctx, regs->hubp0SurfAddrLow, addrLo);
    ops->write32(ops->ctx, regs->otg0MasterUpdateLock, lockVal & ~kOtgMasterUpdateLockMask);

    if (out) out->wroteHardware = true;

    // Bounded poll until SURFACE_UPDATE_PENDING clears
    bool pendingCleared = false;
    uint32_t pollIters  = 0u;
    for (uint32_t i = 0u; i < kDcnFlipPollMaxIters; ++i) {
        pollIters = i + 1u;
        const uint32_t st = ops->read32(ops->ctx, regs->hubp0FlipControl);
        if (st == 0xFFFFFFFFu) {
            if (out) {
                out->pollIterations = pollIters;
                out->status         = kDcnFlipErrDeadMmio;
            }
            if (state) state->lastFlipStatus = kDcnFlipErrDeadMmio;
            return kDcnFlipErrDeadMmio;
        }
        if ((st & kHubpFlipPendingMask) == 0u) {
            pendingCleared = true;
            break;
        }
        if (ops->delayUs) {
            ops->delayUs(ops->ctx, kDcnFlipPollDelayUs);
        }
    }

    if (out) out->pollIterations = pollIters;

    if (!pendingCleared) {
        if (out) out->status = kDcnFlipErrTimeout;
        if (state) state->lastFlipStatus = kDcnFlipErrTimeout;
        return kDcnFlipErrTimeout;
    }

    const uint32_t rbLo = ops->read32(ops->ctx, regs->hubp0SurfAddrLow);
    const uint32_t rbHi = ops->read32(ops->ctx, regs->hubp0SurfAddrHigh);
    if (rbLo == 0xFFFFFFFFu || rbHi == 0xFFFFFFFFu) {
        if (out) out->status = kDcnFlipErrDeadMmio;
        if (state) state->lastFlipStatus = kDcnFlipErrDeadMmio;
        return kDcnFlipErrDeadMmio;
    }
    if ((rbLo & kHubpSurfAddrLowMask) != addrLo || (rbHi & kHubpSurfAddrHighMask) != addrHi) {
        if (out) out->status = kDcnFlipErrVerifyFailed;
        if (state) state->lastFlipStatus = kDcnFlipErrVerifyFailed;
        return kDcnFlipErrVerifyFailed;
    }

    if (out) out->status = kDcnFlipOk;
    if (state) {
        ++state->hwFlipCount;
        state->lastFlipStatus      = kDcnFlipOk;
        state->lastFlipSurfaceAddr = req->surfaceGpuAddr;
    }
    return kDcnFlipOk;
}

#endif // AMDGPU_DCN_FLIP_HPP
