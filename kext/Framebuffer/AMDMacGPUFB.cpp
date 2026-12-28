// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include "AMDMacGPUFB.hpp"
#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>

#define super IOFramebuffer
OSDefineMetaClassAndStructors(AMDMacGPUFB, IOFramebuffer)

bool AMDMacGPUFB::init(OSDictionary *dict) {
    if (!super::init(dict)) return false;
    bzero(&fDmuInfo, sizeof(fDmuInfo));
    bzero(&fDcnState, sizeof(fDcnState));
    bzero(fEdidRaw, sizeof(fEdidRaw));
    bzero(&fEdidSummary, sizeof(fEdidSummary));
    bzero(&fModeTable, sizeof(fModeTable));
    amdgpuResetDcnFlipState(&fFlipState);
    fFlipLock = IOLockAlloc();
    return fFlipLock != nullptr;
}

IOService *AMDMacGPUFB::probe(IOService *provider, SInt32 *score) {
    uint32_t fbEnable = 0u;
    if (!PE_parse_boot_argn("amdgpu_fb_enable", &fbEnable, sizeof(fbEnable)) || fbEnable == 0u) {
        return nullptr; // Dormant unless explicitly opted in via boot-arg
    }
    return super::probe(provider, score);
}

uint64_t AMDMacGPUFB::readProviderUint(IOService *provider, const char *key) {
    if (!provider || !key) return 0ULL;
    OSNumber *num = OSDynamicCast(OSNumber, provider->getProperty(key));
    return num ? num->unsigned64BitValue() : 0ULL;
}

bool AMDMacGPUFB::ensureBar5Mapped(bool needWrite) {
    if (fBar5Map && fMmioBase && (!needWrite || fBar5Writable)) {
        return true;
    }
    if (fBar5Phys == 0ULL || fBar5Size < 0x10000ULL) {
        return false;
    }

    if (fBar5Map) {
        fBar5Map->release();
        fBar5Map  = nullptr;
        fMmioBase = nullptr;
    }
    if (fBar5Desc) {
        fBar5Desc->release();
        fBar5Desc = nullptr;
    }

    const IODirection dir = needWrite ? kIODirectionInOut : kIODirectionIn;
    fBar5Desc = IOMemoryDescriptor::withPhysicalAddress(
        static_cast<IOPhysicalAddress>(fBar5Phys),
        static_cast<IOByteCount>(fBar5Size),
        dir);
    if (!fBar5Desc) return false;

    fBar5Map = fBar5Desc->map();
    if (!fBar5Map) {
        fBar5Desc->release();
        fBar5Desc = nullptr;
        return false;
    }

    fMmioBase     = reinterpret_cast<volatile uint32_t *>(fBar5Map->getVirtualAddress());
    fBar5Writable = needWrite;
    return fMmioBase != nullptr;
}

uint32_t AMDMacGPUFB::readMmio32(uint32_t dwordReg) const {
    if (!fMmioBase || !fBar5Map) return 0xFFFFFFFFu;
    const uint64_t byteOff = static_cast<uint64_t>(dwordReg) * 4ULL;
    if (byteOff + 4ULL > fBar5Map->getLength()) return 0xFFFFFFFFu;
    return fMmioBase[dwordReg];
}

void AMDMacGPUFB::writeMmio32(uint32_t dwordReg, uint32_t value) const {
    if (!fMmioBase || !fBar5Map || !fBar5Writable) return;
    const uint64_t byteOff = static_cast<uint64_t>(dwordReg) * 4ULL;
    if (byteOff + 4ULL > fBar5Map->getLength()) return;
    fMmioBase[dwordReg] = value;
}

uint32_t AMDMacGPUFB::sDcnRead32(void *ctx, uint32_t dwordReg) {
    auto *self = static_cast<AMDMacGPUFB *>(ctx);
    return self ? self->readMmio32(dwordReg) : 0xFFFFFFFFu;
}

void AMDMacGPUFB::sDcnWrite32(void *ctx, uint32_t dwordReg, uint32_t value) {
    auto *self = static_cast<AMDMacGPUFB *>(ctx);
    if (self) self->writeMmio32(dwordReg, value);
}

void AMDMacGPUFB::sDcnDelayUs(void *, uint32_t microseconds) {
    IODelay(microseconds);
}

const AMDGpuDisplayMode *AMDMacGPUFB::findMode(IODisplayModeID displayMode) const {
    for (uint32_t i = 0; i < fModeTable.count; ++i) {
        if (static_cast<IODisplayModeID>(fModeTable.modes[i].modeId) == displayMode) {
            return &fModeTable.modes[i];
        }
    }
    return nullptr;
}

bool AMDMacGPUFB::resolveFlipRegs(AMDGpuDcnFlipRegs *out) const {
    if (!fDmuInfo.valid || !out) return false;
    const AMDGpuDcnRegProfile *profile = amdgpuSelectDcnProfile(fDmuInfo.major, fDmuInfo.minor);
    if (!profile) return false;
    return amdgpuResolveDcnFlipRegs(profile,
                                    fDmuInfo.baseDword,
                                    fHasOtgLockOverride,
                                    fOtgLockOffOverride,
                                    fHasFlipCtrlOverride,
                                    fFlipCtrlOffOverride,
                                    out);
}

void AMDMacGPUFB::probeDcnReadOnly() {
    uint32_t dcnProbe = 0u;
    if (!PE_parse_boot_argn("amdgpu_fb_dcn_probe", &dcnProbe, sizeof(dcnProbe)) || dcnProbe == 0u) {
        setProperty("DCNProbeStatus", "disabled (pass amdgpu_fb_dcn_probe=1 to probe OTG0/HUBP0)");
        return;
    }

    if (!fDmuInfo.valid) {
        setProperty("DCNProbeStatus", "skipped (IP_DMU_0_0 missing; boot AMDGPUBringup with amdgpu_stage>=2)");
        return;
    }

    const AMDGpuDcnRegProfile *profile = amdgpuSelectDcnProfile(fDmuInfo.major, fDmuInfo.minor);
    if (!profile) {
        setProperty("DCNProbeStatus", "unsupported DMU major/minor for DCN register profile");
        return;
    }

    if (!ensureBar5Mapped(false)) {
        setProperty("DCNProbeStatus", "failed to map BAR5 MMIO read-only");
        return;
    }

    const uint32_t base      = fDmuInfo.baseDword;
    const uint32_t otgCtrl   = readMmio32(base + profile->otg0Control);
    const uint32_t otgHTotal = readMmio32(base + profile->otg0HTotal);
    const uint32_t otgHBlank = readMmio32(base + profile->otg0HBlankStartEnd);
    const uint32_t otgHSyncA = readMmio32(base + profile->otg0HSyncA);
    const uint32_t otgVTotal = readMmio32(base + profile->otg0VTotal);
    const uint32_t otgVBlank = readMmio32(base + profile->otg0VBlankStartEnd);
    const uint32_t otgVSyncA = readMmio32(base + profile->otg0VSyncA);
    const uint32_t surfLo    = readMmio32(base + profile->hubp0SurfAddrLow);
    const uint32_t surfHi    = readMmio32(base + profile->hubp0SurfAddrHigh);
    const uint32_t surfCfg   = readMmio32(base + profile->hubp0SurfConfig);

    amdgpuDecodeDcnRegs(otgCtrl, otgHTotal, otgHBlank, otgHSyncA,
                        otgVTotal, otgVBlank, otgVSyncA,
                        surfLo, surfHi, surfCfg, &fDcnState);

    setProperty("DCNProfile", profile->name);
    setProperty("DCNProbeStatus", fDcnState.timingValid ? "probed-valid" : "probed-raw");
}

bool AMDMacGPUFB::tryLoadInjectedEdid() {
    static const char *kEdidKeys[] = { "AAPL,EDID", "EDID", "DisplayEDID" };
    IORegistryEntry *candidates[2] = {
        fBringupProvider,
        fBringupProvider ? fBringupProvider->getParentEntry(gIOServicePlane) : nullptr,
    };

    for (size_t c = 0; c < 2u; ++c) {
        if (!candidates[c]) continue;
        for (size_t k = 0; k < sizeof(kEdidKeys) / sizeof(kEdidKeys[0]); ++k) {
            OSData *blob = OSDynamicCast(OSData, candidates[c]->getProperty(kEdidKeys[k]));
            if (!blob || blob->getLength() < 128u) continue;

            const size_t copyLen = (blob->getLength() >= 256u) ? 256u : 128u;
            const auto *bytes = static_cast<const uint8_t *>(blob->getBytesNoCopy());
            AMDGpuEdidSummary parsed {};
            if (bytes && amdgpuParseEdidBlock0(bytes, copyLen, &parsed)) {
                memcpy(fEdidRaw, bytes, copyLen);
                fEdidLen     = (copyLen == 256u && amdgpuValidateEdidChecksum(fEdidRaw + 128u)) ? 256u : 128u;
                fEdidSummary = parsed;
                fEdidValid   = true;
                setProperty("FBEdidSource", "ioreg-injected");
                return true;
            }
        }
    }
    return false;
}

void AMDMacGPUFB::probeEdid() {
    if (tryLoadInjectedEdid()) {
        return;
    }

    uint32_t edidProbe = 0u;
    if (!PE_parse_boot_argn("amdgpu_fb_edid_probe", &edidProbe, sizeof(edidProbe)) || edidProbe == 0u) {
        setProperty("FBEdidSource", "none (pass amdgpu_fb_edid_probe=1 or inject AAPL,EDID)");
        return;
    }

    if (!fDmuInfo.valid) {
        setProperty("FBEdidSource", "aux-skipped (IP_DMU_0_0 missing; boot with amdgpu_stage>=2)");
        return;
    }

    const AMDGpuDcnRegProfile *profile = amdgpuSelectDcnProfile(fDmuInfo.major, fDmuInfo.minor);
    if (!profile) {
        setProperty("FBEdidSource", "aux-skipped (unsupported DMU generation)");
        return;
    }

    if (!ensureBar5Mapped(true)) {
        setProperty("FBEdidSource", "aux-error (failed to map BAR5 MMIO)");
        return;
    }

    uint32_t auxSegBase = static_cast<uint32_t>(readProviderUint(fBringupProvider, "IP_DMU_0_0_SEG2"));
    uint32_t auxBaseArg = 0u;
    if (PE_parse_boot_argn("amdgpu_fb_aux_base", &auxBaseArg, sizeof(auxBaseArg))) {
        auxSegBase = auxBaseArg;
    }

    uint32_t startIdx  = 0u;
    uint32_t endIdx    = profile->auxCount;
    uint32_t pinnedIdx = 0u;
    if (PE_parse_boot_argn("amdgpu_fb_aux_idx", &pinnedIdx, sizeof(pinnedIdx)) &&
        pinnedIdx < profile->auxCount) {
        startIdx = pinnedIdx;
        endIdx   = pinnedIdx + 1u;
    }

    AMDGpuAuxMmioOps ops { this, sDcnRead32, sDcnWrite32, sDcnDelayUs };
    AMDGpuAuxStatus lastStatus = kAuxErrDeadMmio;

    for (uint32_t idx = startIdx; idx < endIdx; ++idx) {
        const uint32_t auxRegBase =
            auxSegBase + profile->aux0ControlOffset + idx * profile->auxStrideDwords;
        AMDGpuDcnAuxChannel aux(ops, auxRegBase);

        size_t readLen = 0u;
        lastStatus = aux.readFullEdid(fEdidRaw, sizeof(fEdidRaw), &readLen);
        if (lastStatus == kAuxOk && readLen >= 128u &&
            amdgpuParseEdidBlock0(fEdidRaw, readLen, &fEdidSummary)) {
            fEdidLen        = readLen;
            fEdidValid      = true;
            fAuxChannelUsed = static_cast<int32_t>(idx);
            setProperty("FBEdidSource", "dcn-aux");
            setProperty("FBAuxChannelUsed", static_cast<uint64_t>(idx), 32);
            setProperty("FBAuxStatus", static_cast<uint64_t>(0), 32);
            return;
        }
    }

    setProperty("FBEdidSource", "dcn-aux-not-found");
    setProperty("FBAuxStatus", static_cast<uint64_t>(static_cast<int64_t>(lastStatus)), 32);
}

IOReturn AMDMacGPUFB::stageCrtcTimingForMode(const AMDGpuDisplayMode *mode,
                                             bool forceDryRun,
                                             AMDGpuDcnFlipStatus *statusOut) {
    if (statusOut) *statusOut = kDcnFlipErrInvalidArg;
    if (!mode || !fFlipLock) return kIOReturnBadArgument;

    AMDGpuCrtcTimingPlan plan {};
    AMDGpuDcnFlipStatus planStatus = amdgpuBuildCrtcTimingPlan(mode, &plan);
    if (planStatus != kDcnFlipOk) {
        IOLockLock(fFlipLock);
        fFlipState.lastModesetStatus = planStatus;
        AMDGpuDcnFlipState snap = fFlipState;
        IOLockUnlock(fFlipLock);
        publishFlipTelemetry(snap);
        if (statusOut) *statusOut = planStatus;
        return kIOReturnUnsupportedMode;
    }

    const bool useDryRun = forceDryRun || !fAllowHwModeset;
    AMDGpuDcnFlipRegs regs {};
    const bool haveRegs = resolveFlipRegs(&regs);

    if (!useDryRun && (!haveRegs || !ensureBar5Mapped(true))) {
        IOLockLock(fFlipLock);
        fFlipState.lastStagedPlan    = plan;
        fFlipState.lastModesetStatus = kDcnFlipErrDeadMmio;
        AMDGpuDcnFlipState snap = fFlipState;
        IOLockUnlock(fFlipLock);
        publishFlipTelemetry(snap);
        if (statusOut) *statusOut = kDcnFlipErrDeadMmio;
        return kIOReturnNotReady;
    }

    AMDGpuDcnMmioOps ops { this, sDcnRead32, sDcnWrite32, sDcnDelayUs };

    IOLockLock(fFlipLock);
    const AMDGpuDcnFlipStatus st =
        amdgpuStageCrtcTiming(useDryRun ? nullptr : &ops,
                              haveRegs ? &regs : nullptr,
                              &plan,
                              useDryRun,
                              &fFlipState);
    AMDGpuDcnFlipState snap = fFlipState;
    IOLockUnlock(fFlipLock);

    publishFlipTelemetry(snap);
    if (statusOut) *statusOut = st;

    if (st == kDcnFlipOk || st == kDcnFlipOkDryRun) {
        return kIOReturnSuccess;
    }
    if (st == kDcnFlipErrInvalidMode) return kIOReturnUnsupportedMode;
    if (st == kDcnFlipErrDeadMmio)    return kIOReturnNotReady;
    return kIOReturnIOError;
}

IOReturn AMDMacGPUFB::flipPrimarySurface(uint64_t surfaceGpuAddr,
                                         uint32_t rowBytes,
                                         bool immediate,
                                         AMDGpuFlipResult *resultOut) {
    if (!fFlipLock) return kIOReturnNotReady;

    const bool useDryRun = !fAllowHwFlip;
    AMDGpuDcnFlipRegs regs {};
    const bool haveRegs = resolveFlipRegs(&regs);

    if (!useDryRun && (!haveRegs || !ensureBar5Mapped(true))) {
        if (resultOut) {
            *resultOut        = {};
            resultOut->status = kDcnFlipErrDeadMmio;
        }
        IOLockLock(fFlipLock);
        fFlipState.lastFlipStatus = kDcnFlipErrDeadMmio;
        AMDGpuDcnFlipState snap = fFlipState;
        IOLockUnlock(fFlipLock);
        publishFlipTelemetry(snap);
        return kIOReturnNotReady;
    }

    AMDGpuFlipRequest req {};
    req.surfaceGpuAddr = surfaceGpuAddr;
    req.pitchBytes     = rowBytes;
    req.width          = fGopWidth;
    req.height         = fGopHeight;
    req.immediate      = immediate;
    req.dryRun         = useDryRun;

    // Enforce BAR0 aperture bounds when the probed live GOP surface lies inside BAR0
    if (fBar0Phys != 0ULL && fBar0Size > 0ULL &&
        fDcnState.primarySurfaceGpuAddr >= fBar0Phys &&
        fDcnState.primarySurfaceGpuAddr < (fBar0Phys + fBar0Size)) {
        req.hasApertureBounds = true;
        req.apertureBase      = fBar0Phys;
        req.apertureSize      = fBar0Size;
    }

    AMDGpuDcnMmioOps ops { this, sDcnRead32, sDcnWrite32, sDcnDelayUs };
    AMDGpuFlipResult localResult {};

    IOLockLock(fFlipLock);
    const AMDGpuDcnFlipStatus st =
        amdgpuFlipPrimarySurface(useDryRun ? nullptr : &ops,
                                 haveRegs ? &regs : nullptr,
                                 &req,
                                 &localResult,
                                 &fFlipState);
    AMDGpuDcnFlipState snap = fFlipState;
    IOLockUnlock(fFlipLock);

    if (resultOut) *resultOut = localResult;
    publishFlipTelemetry(snap);

    if (st == kDcnFlipOk || st == kDcnFlipOkDryRun) return kIOReturnSuccess;
    if (st == kDcnFlipErrBusy)                      return kIOReturnBusy;
    if (st == kDcnFlipErrTimeout)                   return kIOReturnTimeout;
    if (st == kDcnFlipErrDeadMmio)                  return kIOReturnNotReady;
    return kIOReturnBadArgument;
}

void AMDMacGPUFB::runOptionalFlipSelfTest() {
    if (!fRunFlipSelfTest) {
        setProperty("DCNFlipSelfTestStatus", "disabled (pass amdgpu_fb_flip_selftest=1 to test)");
        return;
    }

    if (!fDcnState.timingValid || fDcnState.primarySurfaceGpuAddr == 0ULL) {
        setProperty("DCNFlipSelfTestStatus", "skipped (boot with amdgpu_fb_dcn_probe=1 for live surface address)");
        return;
    }

    // Same-address flip against the active UEFI GOP primary surface (flicker-free check)
    AMDGpuFlipResult res {};
    const IOReturn kr = flipPrimarySurface(fDcnState.primarySurfaceGpuAddr, fGopRowBytes, false, &res);
    setProperty("DCNFlipSelfTestStatus", amdgpuDcnFlipStatusName(res.status));
    setProperty("DCNFlipSelfTestWroteHw", res.wroteHardware);
    setProperty("DCNFlipSelfTestPolls", static_cast<uint64_t>(res.pollIterations), 32);
    IOLog("AMDMacGPUFB: flip selftest status=%s kr=0x%x hw=%u polls=%u addr=0x%llx\n",
          amdgpuDcnFlipStatusName(res.status),
          static_cast<unsigned int>(kr),
          res.wroteHardware ? 1u : 0u,
          res.pollIterations,
          static_cast<unsigned long long>(res.surfaceGpuAddr));
}

void AMDMacGPUFB::publishFlipTelemetry(const AMDGpuDcnFlipState &snap) {
    setProperty("DCNFlipMode", fAllowHwFlip ? "hw-live" : "dry-run");
    setProperty("DCNModesetMode", fAllowHwModeset ? "hw-otg-live" : "dry-run");
    setProperty("DCNFlipCountDryRun", static_cast<uint64_t>(snap.dryRunFlipCount), 32);
    setProperty("DCNFlipCountHw", static_cast<uint64_t>(snap.hwFlipCount), 32);
    setProperty("DCNModesetCountDryRun", static_cast<uint64_t>(snap.dryRunModesetCount), 32);
    setProperty("DCNModesetCountHw", static_cast<uint64_t>(snap.hwModesetCount), 32);
    setProperty("DCNLastFlipStatus", amdgpuDcnFlipStatusName(snap.lastFlipStatus));
    setProperty("DCNLastModesetStatus", amdgpuDcnFlipStatusName(snap.lastModesetStatus));
    setProperty("DCNLastFlipSurfaceAddr", snap.lastFlipSurfaceAddr, 64);

    if (snap.lastStagedPlan.valid) {
        setProperty("DCNStaged_ModeID", static_cast<uint64_t>(snap.lastStagedPlan.modeId), 32);
        setProperty("DCNStaged_HTotalReg", static_cast<uint64_t>(snap.lastStagedPlan.regHTotal), 32);
        setProperty("DCNStaged_HBlankReg", static_cast<uint64_t>(snap.lastStagedPlan.regHBlankStartEnd), 32);
        setProperty("DCNStaged_HSyncReg", static_cast<uint64_t>(snap.lastStagedPlan.regHSyncA), 32);
        setProperty("DCNStaged_VTotalReg", static_cast<uint64_t>(snap.lastStagedPlan.regVTotal), 32);
        setProperty("DCNStaged_VBlankReg", static_cast<uint64_t>(snap.lastStagedPlan.regVBlankStartEnd), 32);
        setProperty("DCNStaged_VSyncReg", static_cast<uint64_t>(snap.lastStagedPlan.regVSyncA), 32);
        setProperty("DCNStaged_PixelClockHz", snap.lastStagedPlan.targetPixelClockHz, 64);
    }
}

void AMDMacGPUFB::publishFbTelemetry() {
    setProperty("FBProviderDeviceID", static_cast<uint64_t>(fDeviceId), 32);
    setProperty("FBWidth", static_cast<uint64_t>(fGopWidth), 32);
    setProperty("FBHeight", static_cast<uint64_t>(fGopHeight), 32);
    setProperty("FBRowBytes", static_cast<uint64_t>(fGopRowBytes), 32);
    setProperty("FBDepthBits", static_cast<uint64_t>(fDepthBits), 32);
    setProperty("FBPhysBase", fFbPhysBase, 64);
    setProperty("FBByteSize", fFbByteSize, 64);
    setProperty("FBModeCount", static_cast<uint64_t>(fModeTable.count), 32);

    if (fDmuInfo.valid) {
        char dmuBuf[48];
        snprintf(dmuBuf, sizeof(dmuBuf), "v%u.%u.%u base0=0x%x",
                 fDmuInfo.major, fDmuInfo.minor, fDmuInfo.revision, fDmuInfo.baseDword);
        setProperty("FBDmuDetected", dmuBuf);
    }

    if (fDcnState.probed) {
        setProperty("DCN_OTG0_Enabled", fDcnState.otgMasterEnabled);
        setProperty("DCN_OTG0_TimingValid", fDcnState.timingValid);
        setProperty("DCN_OTG0_ActiveWidth", static_cast<uint64_t>(fDcnState.activeWidth), 32);
        setProperty("DCN_OTG0_ActiveHeight", static_cast<uint64_t>(fDcnState.activeHeight), 32);
        setProperty("DCN_OTG0_HTotal", static_cast<uint64_t>(fDcnState.hTotal), 32);
        setProperty("DCN_OTG0_VTotal", static_cast<uint64_t>(fDcnState.vTotal), 32);
        setProperty("DCN_HUBP0_PrimarySurfAddr", fDcnState.primarySurfaceGpuAddr, 64);
        setProperty("DCN_OTG0_RawControl", static_cast<uint64_t>(fDcnState.rawOtgControl), 32);
        setProperty("DCN_HUBP0_RawSurfConfig", static_cast<uint64_t>(fDcnState.rawSurfConfig), 32);
    }

    setProperty("FBEdidValid", fEdidValid);
    if (fEdidValid) {
        setProperty("FBEdidBytes", static_cast<uint64_t>(fEdidLen), 32);
        setProperty("FBEdidManufacturer", fEdidSummary.manufacturer);
        setProperty("FBEdidProductCode", static_cast<uint64_t>(fEdidSummary.productCode), 32);

        char prefBuf[48];
        snprintf(prefBuf, sizeof(prefBuf), "%ux%u@%uHz",
                 fEdidSummary.prefWidth, fEdidSummary.prefHeight, fEdidSummary.prefRefreshHz);
        setProperty("FBEdidPreferredMode", prefBuf);

        if (OSData *edidData = OSData::withBytes(fEdidRaw, static_cast<unsigned int>(fEdidLen))) {
            setProperty("EDID", edidData);
            edidData->release();
        }
    }

    for (uint32_t i = 0; i < fModeTable.count; ++i) {
        const AMDGpuDisplayMode &m = fModeTable.modes[i];
        char keyBuf[24];
        char valBuf[64];
        snprintf(keyBuf, sizeof(keyBuf), "FBMode_%u", m.modeId);
        snprintf(valBuf, sizeof(valBuf), "%ux%u@%uHz%s%s",
                 m.width, m.height, m.refreshHz,
                 m.isSafeGopMode ? " [gop]" : "",
                 m.isPreferred ? " [pref]" : "");
        setProperty(keyBuf, valBuf);
    }

    AMDGpuDcnFlipRegs regs {};
    if (resolveFlipRegs(&regs)) {
        setProperty("DCN_OTG0_LockReg", static_cast<uint64_t>(regs.otg0MasterUpdateLock), 32);
        setProperty("DCN_HUBP0_FlipCtrlReg", static_cast<uint64_t>(regs.hubp0FlipControl), 32);
    }
    setProperty("DCNModesetNote", "M4C stages OTG0 timings only; DCCG pixel clock/PHY reprogram not yet implemented");

    IOLockLock(fFlipLock);
    AMDGpuDcnFlipState snap = fFlipState;
    IOLockUnlock(fFlipLock);
    publishFlipTelemetry(snap);
}

IOReturn AMDMacGPUFB::enableController() {
    fBringupProvider = getProvider();
    if (!fBringupProvider) {
        return kIOReturnNoDevice;
    }

    uint32_t optVal = 0u;
    if (PE_parse_boot_argn("amdgpu_fb_allow_soft_modeset", &optVal, sizeof(optVal)) && optVal != 0u) {
        fAllowSoftSet = true;
    }
    optVal = 0u;
    if (PE_parse_boot_argn("amdgpu_fb_dcn_flip_enable", &optVal, sizeof(optVal)) && optVal != 0u) {
        fAllowHwFlip = true;
    }
    optVal = 0u;
    if (PE_parse_boot_argn("amdgpu_fb_dcn_modeset", &optVal, sizeof(optVal)) && optVal != 0u) {
        fAllowHwModeset = true;
    }
    optVal = 0u;
    if (PE_parse_boot_argn("amdgpu_fb_flip_selftest", &optVal, sizeof(optVal)) && optVal != 0u) {
        fRunFlipSelfTest = true;
    }
    if (PE_parse_boot_argn("amdgpu_fb_otg_lock_off", &fOtgLockOffOverride, sizeof(fOtgLockOffOverride))) {
        fHasOtgLockOverride = true;
    }
    if (PE_parse_boot_argn("amdgpu_fb_flip_ctrl_off", &fFlipCtrlOffOverride, sizeof(fFlipCtrlOffOverride))) {
        fHasFlipCtrlOverride = true;
    }

    fDeviceId   = static_cast<uint32_t>(readProviderUint(fBringupProvider, "PCIDeviceID"));
    fVramSizeMB = static_cast<uint32_t>(readProviderUint(fBringupProvider, "VRAMSizeMB"));
    fBar0Phys   = readProviderUint(fBringupProvider, "BAR0Phys");
    fBar0Size   = readProviderUint(fBringupProvider, "BAR0Size");
    fBar5Phys   = readProviderUint(fBringupProvider, "BAR5Phys");
    fBar5Size   = readProviderUint(fBringupProvider, "BAR5Size");

    if (OSString *dmuProp = OSDynamicCast(OSString, fBringupProvider->getProperty("IP_DMU_0_0"))) {
        amdgpuParseDmuPropString(dmuProp->getCStringNoCopy(), &fDmuInfo);
    }

    PE_Video bootVideo {};
    if (getPlatform() && getPlatform()->getConsoleInfo(&bootVideo) == kIOReturnSuccess &&
        bootVideo.v_baseAddr != 0 && bootVideo.v_width > 0 && bootVideo.v_height > 0) {
        fFbPhysBase  = static_cast<uint64_t>(bootVideo.v_baseAddr);
        fGopWidth    = static_cast<uint32_t>(bootVideo.v_width);
        fGopHeight   = static_cast<uint32_t>(bootVideo.v_height);
        fGopRowBytes = static_cast<uint32_t>(bootVideo.v_rowBytes);
        fDepthBits   = (bootVideo.v_depth > 0) ? static_cast<uint32_t>(bootVideo.v_depth) : 32u;
        fFbByteSize  = static_cast<uint64_t>(fGopRowBytes) * static_cast<uint64_t>(fGopHeight);
    } else if (fBar0Phys != 0ULL && fBar0Size >= 16ULL * 1024ULL * 1024ULL) {
        fFbPhysBase  = fBar0Phys;
        fGopWidth    = 1024u;
        fGopHeight   = 768u;
        fGopRowBytes = fGopWidth * 4u;
        fDepthBits   = 32u;
        fFbByteSize  = static_cast<uint64_t>(fGopRowBytes) * static_cast<uint64_t>(fGopHeight);
    } else {
        setProperty("FBInitError", "Neither UEFI GOP console nor BAR0 aperture is available");
        return kIOReturnNotReady;
    }

    fFbByteSize = (fFbByteSize + 4095ULL) & ~4095ULL;
    fFbAperture = IODeviceMemory::withRange(
        static_cast<IOPhysicalAddress>(fFbPhysBase),
        static_cast<IOByteCount>(fFbByteSize));
    if (!fFbAperture) {
        setProperty("FBInitError", "Failed to create framebuffer IODeviceMemory range");
        return kIOReturnNoMemory;
    }

    if (fBar0Phys != 0ULL && fBar0Size > 0ULL) {
        fVramRange = IODeviceMemory::withRange(
            static_cast<IOPhysicalAddress>(fBar0Phys),
            static_cast<IOByteCount>(fBar0Size));
    } else {
        fVramRange = fFbAperture;
        fVramRange->retain();
    }

    probeDcnReadOnly();
    probeEdid();

    amdgpuBuildModeTable(fGopWidth,
                         fGopHeight,
                         fGopRowBytes,
                         fRefreshHz,
                         fDcnState.timingValid ? &fDcnState : nullptr,
                         fEdidValid ? fEdidRaw : nullptr,
                         fEdidLen,
                         &fModeTable);
    fCurrentModeId = kAMDMacGPUDefaultModeID;

    // Stage Mode 1 (safe GOP) CRTC timing plan in dry-run for IORegistry telemetry
    if (fModeTable.count > 0u && fModeTable.modes[0].hasDetailedTiming) {
        (void)stageCrtcTimingForMode(&fModeTable.modes[0], true, nullptr);
    }

    runOptionalFlipSelfTest();
    publishFbTelemetry();

    IOLog("AMDMacGPUFB: enabled dev=0x%04x gop=%ux%u@%uHz edid=%u(%zuB) modes=%u flip=%s modeset=%s\n",
          fDeviceId, fGopWidth, fGopHeight, fRefreshHz,
          fEdidValid ? 1u : 0u, fEdidLen, fModeTable.count,
          fAllowHwFlip ? "hw" : "dry-run",
          fAllowHwModeset ? "hw" : "dry-run");
    return kIOReturnSuccess;
}

IODeviceMemory *AMDMacGPUFB::getApertureRange(IOPixelAperture aperture) {
    if (aperture != kIOFBSystemAperture || !fFbAperture) {
        return nullptr;
    }
    fFbAperture->retain();
    return fFbAperture;
}

IODeviceMemory *AMDMacGPUFB::getVRAMRange() {
    if (!fVramRange) return nullptr;
    fVramRange->retain();
    return fVramRange;
}

const char *AMDMacGPUFB::getPixelFormats() {
    return IO32BitDirectPixels "\0";
}

IOItemCount AMDMacGPUFB::getDisplayModeCount() {
    return (fModeTable.count > 0u) ? static_cast<IOItemCount>(fModeTable.count) : 1;
}

IOReturn AMDMacGPUFB::getDisplayModes(IODisplayModeID *allDisplayModes) {
    if (!allDisplayModes) return kIOReturnBadArgument;
    if (fModeTable.count == 0u) {
        allDisplayModes[0] = kAMDMacGPUDefaultModeID;
        return kIOReturnSuccess;
    }
    for (uint32_t i = 0; i < fModeTable.count; ++i) {
        allDisplayModes[i] = static_cast<IODisplayModeID>(fModeTable.modes[i].modeId);
    }
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::getInformationForDisplayMode(IODisplayModeID displayMode,
                                                   IODisplayModeInformation *info) {
    const AMDGpuDisplayMode *m = findMode(displayMode);
    if (!info || !m) {
        return kIOReturnBadArgument;
    }
    bzero(info, sizeof(*info));
    info->nominalWidth  = m->width;
    info->nominalHeight = m->height;
    info->refreshRate   = static_cast<IOFixed1616>(m->refreshHz << 16);
    info->maxDepthIndex = 0;
    info->flags         = kDisplayModeValidFlag;
    if (m->isSafeGopMode) {
        info->flags |= kDisplayModeSafeFlag | kDisplayModeDefaultFlag;
    }
    return kIOReturnSuccess;
}

UInt64 AMDMacGPUFB::getPixelFormatsForDisplayMode(IODisplayModeID displayMode, IOIndex depth) {
    (void)displayMode;
    (void)depth;
    return 0ULL;
}

IOReturn AMDMacGPUFB::getPixelInformation(IODisplayModeID displayMode,
                                          IOIndex depth,
                                          IOPixelAperture aperture,
                                          IOPixelInformation *pixelInfo) {
    const AMDGpuDisplayMode *m = findMode(displayMode);
    if (!pixelInfo || !m || depth != 0 || aperture != kIOFBSystemAperture) {
        return kIOReturnBadArgument;
    }

    bzero(pixelInfo, sizeof(*pixelInfo));
    pixelInfo->bytesPerRow       = m->isSafeGopMode ? fGopRowBytes : m->rowBytes;
    pixelInfo->bytesPerPlane     = 0;
    pixelInfo->bitsPerPixel      = 32;
    pixelInfo->pixelType         = kIORGBDirectPixels;
    pixelInfo->componentCount    = 3;
    pixelInfo->bitsPerComponent  = 8;
    pixelInfo->componentMasks[0] = 0x00FF0000u; // Red
    pixelInfo->componentMasks[1] = 0x0000FF00u; // Green
    pixelInfo->componentMasks[2] = 0x000000FFu; // Blue
    strncpy(pixelInfo->pixelFormat, IO32BitDirectPixels, sizeof(pixelInfo->pixelFormat) - 1);
    pixelInfo->flags             = 0;
    pixelInfo->activeWidth       = m->width;
    pixelInfo->activeHeight      = m->height;
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::getCurrentDisplayMode(IODisplayModeID *displayMode, IOIndex *depth) {
    if (displayMode) *displayMode = fCurrentModeId;
    if (depth) *depth = 0;
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::getStartupDisplayMode(IODisplayModeID *displayMode, IOIndex *depth) {
    if (displayMode) *displayMode = kAMDMacGPUDefaultModeID;
    if (depth) *depth = 0;
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::setDisplayMode(IODisplayModeID displayMode, IOIndex depth) {
    const AMDGpuDisplayMode *m = findMode(displayMode);
    if (!m || depth != 0) {
        return kIOReturnUnsupportedMode;
    }

    if (m->isSafeGopMode) {
        if (m->hasDetailedTiming) {
            (void)stageCrtcTimingForMode(m, true, nullptr);
        }
        fCurrentModeId = displayMode;
        return kIOReturnSuccess;
    }

    // Opt-in live OTG0 timing staging when explicitly enabled via amdgpu_fb_dcn_modeset=1
    if (fAllowHwModeset && m->hasDetailedTiming) {
        const IOReturn kr = stageCrtcTimingForMode(m, false, nullptr);
        if (kr == kIOReturnSuccess) {
            fCurrentModeId = displayMode;
        }
        return kr;
    }

    // Stage timing dry-run for inspection without touching live hardware registers
    if (m->hasDetailedTiming) {
        (void)stageCrtcTimingForMode(m, true, nullptr);
    }

    if (fAllowSoftSet && m->width <= fGopWidth && m->height <= fGopHeight) {
        fCurrentModeId = displayMode;
        return kIOReturnSuccess;
    }

    return kIOReturnUnsupportedMode;
}

IOReturn AMDMacGPUFB::setStartupDisplayMode(IODisplayModeID displayMode, IOIndex depth) {
    return setDisplayMode(displayMode, depth);
}

IOReturn AMDMacGPUFB::getTimingInfoForDisplayMode(IODisplayModeID displayMode,
                                                  IOTimingInformation *info) {
    const AMDGpuDisplayMode *m = findMode(displayMode);
    if (!info || !m) {
        return kIOReturnBadArgument;
    }
    bzero(info, sizeof(*info));
    info->appleTimingID = kIOTimingIDInvalid;

    if (m->hasDetailedTiming && m->pixelClockHz > 0ULL) {
        info->flags                                    = kIODetailedTimingValid;
        info->detailedInfo.v2.horizontalActive         = m->width;
        info->detailedInfo.v2.horizontalBlanking       = m->hBlank;
        info->detailedInfo.v2.horizontalSyncOffset     = m->hSyncOffset;
        info->detailedInfo.v2.horizontalSyncPulseWidth = m->hSyncPulse;
        info->detailedInfo.v2.verticalActive           = m->height;
        info->detailedInfo.v2.verticalBlanking         = m->vBlank;
        info->detailedInfo.v2.verticalSyncOffset       = m->vSyncOffset;
        info->detailedInfo.v2.verticalSyncPulseWidth   = m->vSyncPulse;
        info->detailedInfo.v2.pixelClock               = m->pixelClockHz;
        info->detailedInfo.v2.minPixelClock            = m->pixelClockHz;
        info->detailedInfo.v2.maxPixelClock            = m->pixelClockHz;
    }

    return kIOReturnSuccess;
}

IOItemCount AMDMacGPUFB::getConnectionCount() {
    return 1;
}

IOReturn AMDMacGPUFB::connectFlags(IOIndex connectIndex,
                                   IODisplayModeID displayMode,
                                   IOOptionBits *flags) {
    const AMDGpuDisplayMode *m = findMode(displayMode);
    if (connectIndex != 0 || !m || !flags) {
        return kIOReturnBadArgument;
    }
    *flags = kDisplayModeValidFlag;
    if (m->isSafeGopMode) {
        *flags |= kDisplayModeSafeFlag | kDisplayModeDefaultFlag;
    }
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::getAttribute(IOSelect attribute, uintptr_t *value) {
    if (!value) return kIOReturnBadArgument;
    switch (attribute) {
        case kIOHardwareCursorAttribute:
            *value = 0;
            return kIOReturnSuccess;
        default:
            return super::getAttribute(attribute, value);
    }
}

IOReturn AMDMacGPUFB::getAttributeForConnection(IOIndex connectIndex,
                                                IOSelect attribute,
                                                uintptr_t *value) {
    if (connectIndex != 0) return kIOReturnBadArgument;
    switch (attribute) {
        case kConnectionEnable:
        case kConnectionCheckEnable:
            if (value) *value = 1;
            return kIOReturnSuccess;
        case kConnectionFlags:
            if (value) *value = 0;
            return kIOReturnSuccess;
        case kConnectionSupportsHLDDCSense:
            if (fEdidValid) {
                if (value) *value = 1;
                return kIOReturnSuccess;
            }
            return kIOReturnUnsupported;
        default:
            return super::getAttributeForConnection(connectIndex, attribute, value);
    }
}

IOReturn AMDMacGPUFB::setAttributeForConnection(IOIndex connectIndex,
                                                IOSelect attribute,
                                                uintptr_t value) {
    if (connectIndex != 0) return kIOReturnBadArgument;
    switch (attribute) {
        case kConnectionPower:
        case kConnectionEnable:
            (void)value;
            return kIOReturnSuccess;
        default:
            return super::setAttributeForConnection(connectIndex, attribute, value);
    }
}

bool AMDMacGPUFB::hasDDCConnect(IOIndex connectIndex) {
    return (connectIndex == 0) && fEdidValid;
}

IOReturn AMDMacGPUFB::getDDCBlock(IOIndex connectIndex,
                                  UInt32 blockNumber,
                                  IOSelect blockType,
                                  IOOptionBits options,
                                  UInt8 *data,
                                  IOByteCount *length) {
    (void)options;
    if (connectIndex != 0 || !data || !length || blockType != kIODDCBlockTypeEDID) {
        return kIOReturnUnsupported;
    }
    if (!fEdidValid || blockNumber == 0u) {
        return kIOReturnUnsupported;
    }

    const size_t blockOffset = static_cast<size_t>(blockNumber - 1u) * 128u;
    if (blockOffset + 128u > fEdidLen) {
        return kIOReturnNoDevice;
    }

    const IOByteCount copyBytes = (*length < 128u) ? *length : 128u;
    memcpy(data, fEdidRaw + blockOffset, static_cast<size_t>(copyBytes));
    *length = copyBytes;
    return kIOReturnSuccess;
}

void AMDMacGPUFB::stop(IOService *provider) {
    if (fBar5Map) {
        fBar5Map->release();
        fBar5Map      = nullptr;
        fMmioBase     = nullptr;
        fBar5Writable = false;
    }
    if (fBar5Desc) {
        fBar5Desc->release();
        fBar5Desc = nullptr;
    }
    if (fVramRange) {
        fVramRange->release();
        fVramRange = nullptr;
    }
    if (fFbAperture) {
        fFbAperture->release();
        fFbAperture = nullptr;
    }
    super::stop(provider);
}

void AMDMacGPUFB::free() {
    if (fFlipLock) {
        IOLockFree(fFlipLock);
        fFlipLock = nullptr;
    }
    super::free();
}