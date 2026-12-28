// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../kext/Framebuffer/AMDGPUDcnFlip.hpp"

struct MockWriteEvent {
    uint32_t reg;
    uint32_t val;
};

struct MockDcnMmio {
    AMDGpuDcnFlipRegs regs {};
    bool     deadMmio             = false;
    bool     lockBrokenReadback   = false;
    bool     addrIgnoreWrites     = false;
    bool     forcePendingStuck    = false;
    uint32_t pendingPollsToClear  = 0u;

    uint32_t otgControl           = 0x1u;
    uint32_t otgHTotal            = 0u;
    uint32_t otgHBlank            = 0u;
    uint32_t otgHSyncA            = 0u;
    uint32_t otgVTotal            = 0u;
    uint32_t otgVBlank            = 0u;
    uint32_t otgVSyncA            = 0u;
    uint32_t otgMasterUpdateLock  = 0u;
    uint32_t surfAddrLo           = 0x00400000u;
    uint32_t surfAddrHi           = 0x000000F4u;
    uint32_t flipControl          = 0x00000010u; // Pre-existing upper bit to verify preservation

    uint32_t delayCount           = 0u;
    std::vector<MockWriteEvent> writes;

    static uint32_t sRead32(void *ctx, uint32_t reg) {
        auto *m = static_cast<MockDcnMmio *>(ctx);
        if (m->deadMmio) return 0xFFFFFFFFu;
        if (reg == m->regs.otg0Control)          return m->otgControl;
        if (reg == m->regs.otg0HTotal)           return m->otgHTotal;
        if (reg == m->regs.otg0HBlankStartEnd)   return m->otgHBlank;
        if (reg == m->regs.otg0HSyncA)           return m->otgHSyncA;
        if (reg == m->regs.otg0VTotal)           return m->otgVTotal;
        if (reg == m->regs.otg0VBlankStartEnd)   return m->otgVBlank;
        if (reg == m->regs.otg0VSyncA)           return m->otgVSyncA;
        if (reg == m->regs.otg0MasterUpdateLock) return m->otgMasterUpdateLock;
        if (reg == m->regs.hubp0SurfAddrLow)     return m->surfAddrLo;
        if (reg == m->regs.hubp0SurfAddrHigh)    return m->surfAddrHi;
        if (reg == m->regs.hubp0FlipControl) {
            if (!m->forcePendingStuck && (m->flipControl & kHubpFlipPendingMask) != 0u) {
                if (m->pendingPollsToClear > 0u) {
                    --m->pendingPollsToClear;
                } else {
                    m->flipControl &= ~kHubpFlipPendingMask;
                }
            }
            return m->flipControl;
        }
        return 0u;
    }

    static void sWrite32(void *ctx, uint32_t reg, uint32_t val) {
        auto *m = static_cast<MockDcnMmio *>(ctx);
        if (m->deadMmio) return;
        m->writes.push_back({ reg, val });

        if (reg == m->regs.otg0MasterUpdateLock) {
            m->otgMasterUpdateLock = val;
        } else if (reg == m->regs.otg0HTotal) {
            if (!m->lockBrokenReadback) m->otgHTotal = val;
        } else if (reg == m->regs.otg0HBlankStartEnd) {
            m->otgHBlank = val;
        } else if (reg == m->regs.otg0HSyncA) {
            m->otgHSyncA = val;
        } else if (reg == m->regs.otg0VTotal) {
            if (!m->lockBrokenReadback) m->otgVTotal = val;
        } else if (reg == m->regs.otg0VBlankStartEnd) {
            m->otgVBlank = val;
        } else if (reg == m->regs.otg0VSyncA) {
            m->otgVSyncA = val;
        } else if (reg == m->regs.hubp0FlipControl) {
            m->flipControl = val;
        } else if (reg == m->regs.hubp0SurfAddrHigh) {
            if (!m->addrIgnoreWrites) m->surfAddrHi = val;
        } else if (reg == m->regs.hubp0SurfAddrLow) {
            if (!m->addrIgnoreWrites) m->surfAddrLo = val;
            if (m->forcePendingStuck || m->pendingPollsToClear > 0u) {
                m->flipControl |= kHubpFlipPendingMask; // Latch pending on LOW write
            }
        }
    }

    static void sDelayUs(void *ctx, uint32_t) {
        auto *m = static_cast<MockDcnMmio *>(ctx);
        ++m->delayCount;
    }
};

static AMDGpuDisplayMode make1080p60() {
    AMDGpuDisplayMode m {};
    m.modeId            = 1u;
    m.width             = 1920u;
    m.height            = 1080u;
    m.refreshHz         = 60u;
    m.rowBytes          = 1920u * 4u;
    m.hBlank            = 280u;
    m.vBlank            = 45u;
    m.hSyncOffset       = 88u;
    m.hSyncPulse        = 44u;
    m.vSyncOffset       = 4u;
    m.vSyncPulse        = 5u;
    m.pixelClockHz      = 148500000ULL;
    m.hasDetailedTiming = true;
    m.isSafeGopMode     = true;
    return m;
}

static AMDGpuDisplayMode make4k60() {
    AMDGpuDisplayMode m {};
    m.modeId            = 3u;
    m.width             = 3840u;
    m.height            = 2160u;
    m.refreshHz         = 60u;
    m.rowBytes          = 3840u * 4u;
    m.hBlank            = 560u;
    m.vBlank            = 90u;
    m.hSyncOffset       = 176u;
    m.hSyncPulse        = 88u;
    m.vSyncOffset       = 8u;
    m.vSyncPulse        = 10u;
    m.pixelClockHz      = 594000000ULL;
    m.hasDetailedTiming = true;
    return m;
}

int main() {
    const AMDGpuDcnRegProfile *p32 = amdgpuSelectDcnProfile(3, 2);
    assert(p32 != nullptr);

    // 1. Register resolution with defaults and explicit overrides
    {
        AMDGpuDcnFlipRegs regs {};
        assert(amdgpuResolveDcnFlipRegs(p32, 0x12u, false, 0u, false, 0u, &regs));
        assert(regs.otg0MasterUpdateLock == 0x12u + p32->otg0MasterUpdateLock);
        assert(regs.hubp0FlipControl == 0x12u + p32->hubp0FlipControl);

        assert(amdgpuResolveDcnFlipRegs(p32, 0x12u, true, 0x2100u, true, 0x0700u, &regs));
        assert(regs.otg0MasterUpdateLock == 0x2112u);
        assert(regs.hubp0FlipControl == 0x0712u);
    }

    // 2. CRTC timing plan round-trip with amdgpuDecodeDcnRegs() (1080p60 & 4K60)
    {
        const AMDGpuDisplayMode m1080 = make1080p60();
        AMDGpuCrtcTimingPlan plan1080 {};
        assert(amdgpuBuildCrtcTimingPlan(&m1080, &plan1080) == kDcnFlipOk);
        assert(plan1080.valid);
        assert(plan1080.regHTotal == 2200u - 1u);
        assert(plan1080.regHBlankStartEnd == ((192u << 16) | 2112u));
        assert(plan1080.regHSyncA == ((44u << 16) | 0u));
        assert(plan1080.regVTotal == 1125u - 1u);
        assert(plan1080.regVBlankStartEnd == ((41u << 16) | 1121u));
        assert(plan1080.regVSyncA == ((5u << 16) | 0u));

        AMDGpuDcnTimingState dec {};
        amdgpuDecodeDcnRegs(0x1u, plan1080.regHTotal, plan1080.regHBlankStartEnd, plan1080.regHSyncA,
                            plan1080.regVTotal, plan1080.regVBlankStartEnd, plan1080.regVSyncA,
                            0x00400000u, 0x000000F4u, 0x0u, &dec);
        assert(dec.timingValid && dec.activeWidth == 1920u && dec.activeHeight == 1080u);
        assert(dec.hTotal == 2200u && dec.vTotal == 1125u);
        assert(dec.hSyncWidth == 44u && dec.vSyncWidth == 5u);

        const AMDGpuDisplayMode m4k = make4k60();
        AMDGpuCrtcTimingPlan plan4k {};
        assert(amdgpuBuildCrtcTimingPlan(&m4k, &plan4k) == kDcnFlipOk);
        amdgpuDecodeDcnRegs(0x1u, plan4k.regHTotal, plan4k.regHBlankStartEnd, plan4k.regHSyncA,
                            plan4k.regVTotal, plan4k.regVBlankStartEnd, plan4k.regVSyncA,
                            0x00400000u, 0x000000F4u, 0x0u, &dec);
        assert(dec.timingValid && dec.activeWidth == 3840u && dec.activeHeight == 2160u);
        assert(dec.hTotal == 4400u && dec.vTotal == 2250u);

        // Reject modes missing DTD or with overflowing sync fields
        AMDGpuDisplayMode bad = m1080;
        bad.hasDetailedTiming = false;
        assert(amdgpuBuildCrtcTimingPlan(&bad, &plan1080) == kDcnFlipErrInvalidMode);

        bad = m1080;
        bad.hSyncOffset = 260u;
        bad.hSyncPulse  = 40u; // 260 + 40 > 280
        assert(amdgpuBuildCrtcTimingPlan(&bad, &plan1080) == kDcnFlipErrInvalidMode);

        bad = m1080;
        bad.hBlank = 16000u; // total exceeds 14-bit field
        assert(amdgpuBuildCrtcTimingPlan(&bad, &plan1080) == kDcnFlipErrInvalidMode);
    }

    // 3. Dry-run & live OTG0 CRTC timing staging (lock -> 6 regs -> unlock + readback verify)
    {
        MockDcnMmio mock {};
        assert(amdgpuResolveDcnFlipRegs(p32, 0x12u, false, 0u, false, 0u, &mock.regs));
        AMDGpuDcnMmioOps ops { &mock, MockDcnMmio::sRead32, MockDcnMmio::sWrite32, MockDcnMmio::sDelayUs };
        AMDGpuDcnFlipState st {};
        amdgpuResetDcnFlipState(&st);

        const AMDGpuDisplayMode m4k = make4k60();
        AMDGpuCrtcTimingPlan plan {};
        assert(amdgpuBuildCrtcTimingPlan(&m4k, &plan) == kDcnFlipOk);

        // Dry-run must perform zero MMIO writes
        assert(amdgpuStageCrtcTiming(&ops, &mock.regs, &plan, true, &st) == kDcnFlipOkDryRun);
        assert(mock.writes.empty() && st.dryRunModesetCount == 1u && st.lastStagedPlan.valid);

        // Live write sequence
        assert(amdgpuStageCrtcTiming(&ops, &mock.regs, &plan, false, &st) == kDcnFlipOk);
        assert(st.hwModesetCount == 1u);
        assert(mock.writes.size() == 8u);
        assert(mock.writes[0].reg == mock.regs.otg0MasterUpdateLock && (mock.writes[0].val & kOtgMasterUpdateLockMask) != 0u);
        assert(mock.writes[1].reg == mock.regs.otg0HTotal && mock.writes[1].val == plan.regHTotal);
        assert(mock.writes[6].reg == mock.regs.otg0VSyncA && mock.writes[6].val == plan.regVSyncA);
        assert(mock.writes[7].reg == mock.regs.otg0MasterUpdateLock && (mock.writes[7].val & kOtgMasterUpdateLockMask) == 0u);
        assert(mock.otgMasterUpdateLock == 0u);

        // Broken readback must report verify failure AND still release update lock
        mock.lockBrokenReadback = true;
        mock.otgHTotal = 0u;
        assert(amdgpuStageCrtcTiming(&ops, &mock.regs, &plan, false, &st) == kDcnFlipErrVerifyFailed);
        assert(mock.otgMasterUpdateLock == 0u);

        // Dead MMIO must abort immediately with zero writes
        mock.writes.clear();
        mock.deadMmio = true;
        assert(amdgpuStageCrtcTiming(&ops, &mock.regs, &plan, false, &st) == kDcnFlipErrDeadMmio);
        assert(mock.writes.empty());
    }

    // 4. HUBP0 primary surface page flip: dry-run, vsync with pending poll, immediate, guards
    {
        MockDcnMmio mock {};
        assert(amdgpuResolveDcnFlipRegs(p32, 0x12u, false, 0u, false, 0u, &mock.regs));
        AMDGpuDcnMmioOps ops { &mock, MockDcnMmio::sRead32, MockDcnMmio::sWrite32, MockDcnMmio::sDelayUs };
        AMDGpuDcnFlipState st {};
        amdgpuResetDcnFlipState(&st);

        AMDGpuFlipRequest req {};
        req.surfaceGpuAddr    = 0x000000F401000000ULL;
        req.pitchBytes        = 7680u;
        req.width             = 1920u;
        req.height            = 1080u;
        req.immediate         = false;
        req.dryRun            = true;
        req.hasApertureBounds = true;
        req.apertureBase      = 0x000000F400000000ULL;
        req.apertureSize      = 256ULL * 1024ULL * 1024ULL;

        AMDGpuFlipResult res {};

        // Dry-run: zero writes
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &req, &res, &st) == kDcnFlipOkDryRun);
        assert(mock.writes.empty() && !res.wroteHardware);
        assert(res.addrHigh == 0xF4u && res.addrLow == 0x01000000u);
        assert(st.dryRunFlipCount == 1u);

        // Live vsync flip: inject 3 pending polls before clearing
        req.dryRun = false;
        mock.pendingPollsToClear = 3u;
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &req, &res, &st) == kDcnFlipOk);
        assert(res.wroteHardware && res.pollIterations == 4u && mock.delayCount == 3u);
        assert(st.hwFlipCount == 1u && st.lastFlipSurfaceAddr == req.surfaceGpuAddr);

        // Verify strict ordering: lock -> flipCtrl -> HIGH -> LOW -> unlock
        assert(mock.writes.size() == 5u);
        assert(mock.writes[0].reg == mock.regs.otg0MasterUpdateLock && (mock.writes[0].val & kOtgMasterUpdateLockMask) != 0u);
        assert(mock.writes[1].reg == mock.regs.hubp0FlipControl && mock.writes[1].val == 0x00000010u); // upper bit preserved, immediate=0
        assert(mock.writes[2].reg == mock.regs.hubp0SurfAddrHigh && mock.writes[2].val == 0xF4u);
        assert(mock.writes[3].reg == mock.regs.hubp0SurfAddrLow && mock.writes[3].val == 0x01000000u);
        assert(mock.writes[4].reg == mock.regs.otg0MasterUpdateLock && (mock.writes[4].val & kOtgMasterUpdateLockMask) == 0u);

        // Live immediate flip: sets bit 0 while keeping bit 4
        mock.writes.clear();
        req.immediate = true;
        req.surfaceGpuAddr = 0x000000F402000000ULL;
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &req, &res, &st) == kDcnFlipOk);
        assert(mock.writes[1].val == 0x00000011u);

        // Validation guards
        AMDGpuFlipRequest bad = req;
        bad.surfaceGpuAddr = 0x000000F402000080ULL; // not 256-byte aligned
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &bad, &res, &st) == kDcnFlipErrUnaligned);

        bad = req;
        bad.surfaceGpuAddr = 0x0001000000000000ULL; // exceeds 48-bit MC range
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &bad, &res, &st) == kDcnFlipErrOutOfBounds);

        bad = req;
        bad.pitchBytes = 7684u; // not 256-byte aligned
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &bad, &res, &st) == kDcnFlipErrUnaligned);

        bad = req;
        bad.pitchBytes = 4096u; // < 1920 * 4
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &bad, &res, &st) == kDcnFlipErrInvalidArg);

        bad = req;
        bad.surfaceGpuAddr = 0x000000F40FF00000ULL; // 1920x1080 spills past 256 MiB aperture end
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &bad, &res, &st) == kDcnFlipErrOutOfBounds);

        // Busy flip rejection (must perform zero writes)
        mock.writes.clear();
        mock.flipControl |= kHubpFlipPendingMask;
        mock.forcePendingStuck = true;
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &req, &res, &st) == kDcnFlipErrBusy);
        assert(mock.writes.empty());

        // Timeout when pending never clears
        mock.flipControl &= ~kHubpFlipPendingMask;
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &req, &res, &st) == kDcnFlipErrTimeout);
        assert(res.pollIterations == kDcnFlipPollMaxIters);
        assert(mock.otgMasterUpdateLock == 0u);

        // Verify failure when address registers ignore writes
        mock.forcePendingStuck = false;
        mock.flipControl &= ~kHubpFlipPendingMask;
        mock.addrIgnoreWrites = true;
        req.surfaceGpuAddr = 0x000000F403000000ULL;
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &req, &res, &st) == kDcnFlipErrVerifyFailed);

        // Dead MMIO
        mock.writes.clear();
        mock.deadMmio = true;
        assert(amdgpuFlipPrimarySurface(&ops, &mock.regs, &req, &res, &st) == kDcnFlipErrDeadMmio);
        assert(mock.writes.empty());
    }

    std::printf("dcn_flip_test: all assertions passed.\n");
    return 0;
}
