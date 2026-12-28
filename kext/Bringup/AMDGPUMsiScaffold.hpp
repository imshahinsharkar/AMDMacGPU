// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_MSI_SCAFFOLD_HPP
#define AMDGPU_MSI_SCAFFOLD_HPP

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOFilterInterruptEventSource.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <libkern/OSAtomic.h>
#include <pexpert/pexpert.h>
#include "AMDGPUHwInit.hpp"

struct AMDGpuM6BootArgs {
    bool                 enableMsi;
    bool                 vmLive;
    bool                 vmMmhub;
    bool                 cpLive;
    bool                 cpDoorbellEn;
    bool                 ihLive;
    AMDGpuHwInitOverrides overrides;
};

static inline void amdgpuParseM6BootArgs(AMDGpuM6BootArgs *out) {
    if (!out) return;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));

    uint32_t v = 0u;
    if (PE_parse_boot_argn("amdgpu_enable_msi", &v, sizeof(v)) && v != 0u)      out->enableMsi = true;
    v = 0u;
    if (PE_parse_boot_argn("amdgpu_m6_vm_live", &v, sizeof(v)) && v != 0u)      out->vmLive = true;
    v = 0u;
    if (PE_parse_boot_argn("amdgpu_m6_vm_mmhub", &v, sizeof(v)) && v != 0u)     out->vmMmhub = true;
    v = 0u;
    if (PE_parse_boot_argn("amdgpu_m6_cp_live", &v, sizeof(v)) && v != 0u)      out->cpLive = true;
    v = 0u;
    if (PE_parse_boot_argn("amdgpu_m6_doorbell_en", &v, sizeof(v)) && v != 0u)  out->cpDoorbellEn = true;
    v = 0u;
    if (PE_parse_boot_argn("amdgpu_m6_ih_live", &v, sizeof(v)) && v != 0u)      out->ihLive = true;

    if (PE_parse_boot_argn("amdgpu_m6_gc_vm_cntl_off", &out->overrides.gcVmCntlOff, sizeof(uint32_t))) {
        out->overrides.hasGcVmCntl = true;
    }
    if (PE_parse_boot_argn("amdgpu_m6_cp_rb0_base_off", &out->overrides.cpRb0BaseOff, sizeof(uint32_t))) {
        out->overrides.hasCpRb0Base = true;
    }
    if (PE_parse_boot_argn("amdgpu_m6_cp_me_cntl_off", &out->overrides.cpMeCntlOff, sizeof(uint32_t))) {
        out->overrides.hasCpMeCntl = true;
    }
    if (PE_parse_boot_argn("amdgpu_m6_ih_rb_cntl_off", &out->overrides.ihRbCntlOff, sizeof(uint32_t))) {
        out->overrides.hasIhRbCntl = true;
    }
    if (PE_parse_boot_argn("amdgpu_m6_me_halt_mask", &out->overrides.meHaltMask, sizeof(uint32_t))) {
        out->overrides.hasMeHaltMask = true;
    }
}

class AMDGPUMsiScaffold {
public:
    static constexpr uint32_t kDefaultIhRingBytes = 65536u;
    static constexpr uint32_t kMaxDrainPerAction  = 64u;

    IOReturn start(IOService *owner,
                   IOPCIDevice *pci,
                   IOWorkLoop *workLoop,
                   const AMDGpuHwInitRegs *regs,
                   const AMDGpuMmioOps *mmioOps,
                   bool ihLiveWrite,
                   AMDGpuM6StatusOut *statusOut) {
        if (!owner || !pci || !regs) return kIOReturnBadArgument;

        fLock = IOLockAlloc();
        if (!fLock) return kIOReturnNoMemory;

        fWorkLoop     = workLoop;
        fOwnsWorkLoop = false;
        if (!fWorkLoop) {
            fWorkLoop = IOWorkLoop::workLoop();
            if (!fWorkLoop) return kIOReturnNoMemory;
            fOwnsWorkLoop = true;
        }

        fRegs        = *regs;
        fMmioOps     = mmioOps ? *mmioOps : AMDGpuMmioOps {};
        fIvBytes     = (regs->ivEntryBytes == 16u) ? 16u : 32u;
        fRingBytes   = kDefaultIhRingBytes;
        fHwIhEnabled = false;

        // 1. Locate a real PCI MSI vector (never blindly assume interrupt index 0)
        int foundIdx = -1;
        for (int idx = 0; idx < 16; ++idx) {
            int intType = 0;
            if (pci->getInterruptType(idx, &intType) != kIOReturnSuccess) break;
            if ((intType & kIOInterruptTypePCIMessaged) != 0) {
                foundIdx = idx;
                break;
            }
        }
        if (foundIdx < 0) {
            IOLog("AMDGPUBringup: M6 MSI vector not found on PCI device; skipping IH arm\n");
            if (statusOut) statusOut->lastIhStatus = kM6ErrUnsupported;
            return kIOReturnUnsupported;
        }
        fMsiIndex = static_cast<uint32_t>(foundIdx);

        // 2. Allocate physically contiguous 4 KiB-aligned IH ring + WB WPTR page (<= 48-bit PA)
        const IOOptionBits memOpts = kIODirectionInOut | kIOMemoryPhysicallyContiguous;
        fIhRingDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task, memOpts, fRingBytes, 0x0000FFFFFFFFF000ULL);
        fIhWptrDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task, memOpts, 4096u, 0x0000FFFFFFFFF000ULL);
        if (!fIhRingDesc || !fIhWptrDesc) {
            stopAndCleanup();
            return kIOReturnNoMemory;
        }

        fIhRingMap = fIhRingDesc->map(kIOMapInhibitCache);
        fIhWptrMap = fIhWptrDesc->map(kIOMapInhibitCache);
        if (!fIhRingMap || !fIhWptrMap) {
            stopAndCleanup();
            return kIOReturnNoMemory;
        }

        fIhRingCpu = reinterpret_cast<volatile uint8_t *>(fIhRingMap->getVirtualAddress());
        fIhWptrCpu = reinterpret_cast<volatile uint32_t *>(fIhWptrMap->getVirtualAddress());
        bzero(const_cast<uint8_t *>(fIhRingCpu), fRingBytes);
        bzero(const_cast<uint32_t *>(fIhWptrCpu), 4096u);

        IOByteCount ringSegLen = 0;
        IOByteCount wptrSegLen = 0;
        fIhRingPhys = static_cast<uint64_t>(fIhRingDesc->getPhysicalSegment(0, &ringSegLen, kIOMemoryMapperNone));
        fIhWptrPhys = static_cast<uint64_t>(fIhWptrDesc->getPhysicalSegment(0, &wptrSegLen, kIOMemoryMapperNone));
        if (fIhRingPhys == 0ULL || ringSegLen < fRingBytes || fIhWptrPhys == 0ULL || wptrSegLen < 4u) {
            stopAndCleanup();
            return kIOReturnNoMemory;
        }

        // 3. Stage (dry-run by default) or live-program OSSSYS IH ring registers
        AMDGpuIhRingConfig ihCfg {};
        ihCfg.ihRingPhysAddr = fIhRingPhys;
        ihCfg.ihWptrPhysAddr = fIhWptrPhys;
        ihCfg.ringSizeBytes  = fRingBytes;
        ihCfg.ivEntryBytes   = fIvBytes;

        AMDGpuIhRingProgram ihProg {};
        AMDGpuM6StatusCode st = amdgpuBuildIhRingConfig(ihCfg, &ihProg);
        if (st != kM6Ok) {
            if (statusOut) statusOut->lastIhStatus = st;
            stopAndCleanup();
            return kIOReturnBadArgument;
        }

        st = amdgpuInitIhRing(ihLiveWrite ? &fMmioOps : nullptr, &fRegs, &ihProg, !ihLiveWrite, statusOut);
        if (st != kM6Ok && st != kM6OkDryRun) {
            stopAndCleanup();
            return kIOReturnIOError;
        }
        fHwIhEnabled = (st == kM6Ok);

        // 4. Attach lock-free top-half filter + workloop bottom-half drain
        fIntrSource = IOFilterInterruptEventSource::filterInterruptEventSource(
            owner,
            reinterpret_cast<IOInterruptEventAction>(&AMDGPUMsiScaffold::sInterruptAction),
            reinterpret_cast<IOFilterInterruptAction>(&AMDGPUMsiScaffold::sInterruptFilter),
            pci,
            foundIdx);
        if (!fIntrSource) {
            stopAndCleanup();
            return kIOReturnNoMemory;
        }

        if (fWorkLoop->addEventSource(fIntrSource) != kIOReturnSuccess) {
            fIntrSource->release();
            fIntrSource = nullptr;
            stopAndCleanup();
            return kIOReturnInternalError;
        }
        fIntrSource->enable();

        if (statusOut) {
            statusOut->msiIndex = fMsiIndex;
            statusOut->m6Flags |= kM6FlagMsiRegistered;
        }
        return kIOReturnSuccess;
    }

    // Callable from top-half filter context: zero locks, zero allocations, zero MMIO reads.
    bool filterTopHalf() {
        if (!fIhWptrCpu) return false;
        const uint32_t wptr = *fIhWptrCpu;
        if (wptr != fFilterLastWptr && wptr < fRingBytes) {
            fFilterLastWptr = wptr;
            OSIncrementAtomic(&fFilterFiredCount);
            return true;
        }
        return false;
    }

    // Callable from workloop context: drains pending IV entries and advances IH_RB_RPTR.
    void drainIhRing() {
        if (!fIhRingCpu || !fIhWptrCpu || !fLock) return;

        IOLockLock(fLock);
        const uint32_t wptr = *fIhWptrCpu;
        uint32_t pending = amdgpuIhPendingBytes(wptr, fIhRptrBytes, fRingBytes, fIvBytes);
        uint32_t drained = 0u;

        while (pending >= fIvBytes && drained < kMaxDrainPerAction) {
            const uint32_t *entry =
                reinterpret_cast<const uint32_t *>(const_cast<const uint8_t *>(fIhRingCpu + fIhRptrBytes));
            AMDGpuIhDecodedIv iv {};
            if (amdgpuDecodeIhEntry(entry, fIvBytes, &iv)) {
                fLastClientSrc = amdgpuPackIhClientSrc(iv);
                fLastSrcData0  = iv.srcData[0];
            }
            fIhRptrBytes = (fIhRptrBytes + fIvBytes) & (fRingBytes - 1u);
            pending -= fIvBytes;
            ++drained;
        }

        if (drained > 0u) {
            fLastWptrObserved = wptr;
            if (fHwIhEnabled && fMmioOps.write32 && fRegs.osssysValid) {
                fMmioOps.write32(fMmioOps.ctx, fRegs.ihRbRptr, fIhRptrBytes);
            }
        }
        OSIncrementAtomic(&fHandlerFiredCount);
        IOLockUnlock(fLock);
    }

    void snapshotStats(AMDGpuM6StatusOut *statusOut) const {
        if (!statusOut) return;
        statusOut->msiIndex          = fMsiIndex;
        statusOut->msiInterruptCount = static_cast<uint32_t>(fFilterFiredCount);
        statusOut->ihWptrBytes       = fLastWptrObserved;
        statusOut->ihRptrBytes       = fIhRptrBytes;
        statusOut->ihLastClientSrc   = fLastClientSrc;
        statusOut->ihLastSrcData0    = fLastSrcData0;
    }

    void stopAndCleanup() {
        if (fHwIhEnabled && fMmioOps.read32 && fMmioOps.write32 && fRegs.osssysValid) {
            const uint32_t cur = fMmioOps.read32(fMmioOps.ctx, fRegs.ihRbCntl);
            if (cur != 0xFFFFFFFFu) {
                fMmioOps.write32(fMmioOps.ctx, fRegs.ihRbCntl, cur & ~kIhRbCntlEnableBit);
            }
            const uint32_t ic = fMmioOps.read32(fMmioOps.ctx, fRegs.ihCntl);
            if (ic != 0xFFFFFFFFu) {
                fMmioOps.write32(fMmioOps.ctx, fRegs.ihCntl, ic & ~kIhCntlIntrEnBit);
            }
            fHwIhEnabled = false;
        }

        if (fIntrSource) {
            fIntrSource->disable();
            if (fWorkLoop) fWorkLoop->removeEventSource(fIntrSource);
            fIntrSource->release();
            fIntrSource = nullptr;
        }

        if (fOwnsWorkLoop && fWorkLoop) {
            fWorkLoop->release();
            fWorkLoop = nullptr;
            fOwnsWorkLoop = false;
        }

        if (fIhRingMap) { fIhRingMap->release(); fIhRingMap = nullptr; fIhRingCpu = nullptr; }
        if (fIhWptrMap) { fIhWptrMap->release(); fIhWptrMap = nullptr; fIhWptrCpu = nullptr; }
        if (fIhRingDesc) { fIhRingDesc->release(); fIhRingDesc = nullptr; }
        if (fIhWptrDesc) { fIhWptrDesc->release(); fIhWptrDesc = nullptr; }

        if (fLock) {
            IOLockFree(fLock);
            fLock = nullptr;
        }
    }

private:
    static bool sInterruptFilter(OSObject *owner, IOFilterInterruptEventSource *sender);
    static void sInterruptAction(OSObject *owner, IOInterruptEventSource *sender, int count);

    IOLock                         *fLock              = nullptr;
    IOWorkLoop                     *fWorkLoop          = nullptr;
    IOFilterInterruptEventSource   *fIntrSource        = nullptr;
    bool                            fOwnsWorkLoop      = false;
    bool                            fHwIhEnabled       = false;

    IOBufferMemoryDescriptor       *fIhRingDesc        = nullptr;
    IOBufferMemoryDescriptor       *fIhWptrDesc        = nullptr;
    IOMemoryMap                    *fIhRingMap         = nullptr;
    IOMemoryMap                    *fIhWptrMap         = nullptr;
    volatile uint8_t               *fIhRingCpu         = nullptr;
    volatile uint32_t              *fIhWptrCpu         = nullptr;
    uint64_t                        fIhRingPhys        = 0ULL;
    uint64_t                        fIhWptrPhys        = 0ULL;
    uint32_t                        fRingBytes         = kDefaultIhRingBytes;
    uint32_t                        fIvBytes           = 32u;

    uint32_t                        fMsiIndex          = kM6InvalidMsiIndex;
    volatile SInt32                 fFilterFiredCount  = 0;
    volatile SInt32                 fHandlerFiredCount = 0;
    uint32_t                        fFilterLastWptr    = 0u;
    uint32_t                        fLastWptrObserved  = 0u;
    uint32_t                        fIhRptrBytes       = 0u;
    uint32_t                        fLastClientSrc     = 0u;
    uint32_t                        fLastSrcData0      = 0u;

    AMDGpuHwInitRegs                fRegs {};
    AMDGpuMmioOps                   fMmioOps {};
};

class AMDGPUM6BringupUnit {
public:
    void init() {
        amdgpuResetM6Status(&fStatus);
    }

    void configureAndStage(IOService *owner,
                           IOPCIDevice *pci,
                           IOWorkLoop *workLoop,
                           const AMDGpuIpDiscoveryResult *ip,
                           const AMDGpuMmioOps *mmioOps,
                           uint64_t gartPtBasePhys,
                           uint64_t gartApertureBase,
                           uint64_t gartApertureSize,
                           uint64_t cpRingGpuAddr,
                           uint64_t cpRptrWbGpuAddr,
                           uint32_t cpRingSizeBytes,
                           uint32_t doorbellDwordOffset) {
        amdgpuResetM6Status(&fStatus);
        amdgpuParseM6BootArgs(&fArgs);

        const AMDGpuHwInitProfile *profile = nullptr;
        const AMDGpuM6StatusCode resSt =
            amdgpuResolveHwInitRegs(ip, fArgs.overrides, &fRegs, &profile);
        if (resSt != kM6Ok || !profile) {
            fStatus.lastVmStatus = resSt;
            fStatus.lastCpStatus = resSt;
            fStatus.lastIhStatus = resSt;
            publishTelemetry(owner);
            return;
        }

        fStatus.activeGfxGen    = static_cast<uint32_t>(profile->gen);
        fStatus.gcBaseDword     = fRegs.gcBaseDword;
        fStatus.mmhubBaseDword  = fRegs.mmhubBaseDword;
        fStatus.osssysBaseDword = fRegs.osssysBaseDword;

        // 1. VM_CONTEXT0 GART page-table staging (or opt-in live write)
        if (gartPtBasePhys != 0ULL && gartApertureSize > 0ULL) {
            AMDGpuVmCtx0Config vmCfg {};
            vmCfg.ptBasePhys   = gartPtBasePhys;
            vmCfg.apertureBase = gartApertureBase;
            vmCfg.apertureSize = gartApertureSize;
            vmCfg.systemRamPt  = true;

            AMDGpuVmCtx0Program vmProg {};
            const AMDGpuM6StatusCode buildVm = amdgpuBuildGartVmCtx0Config(vmCfg, &vmProg);
            if (buildVm == kM6Ok) {
                (void)amdgpuProgramVmCtx0(
                    fArgs.vmLive ? mmioOps : nullptr,
                    &fRegs,
                    &vmProg,
                    fArgs.vmMmhub,
                    !fArgs.vmLive,
                    &fStatus);
            } else {
                fStatus.lastVmStatus = buildVm;
            }
        }

        // 2. CP/GFX0 ring staging (or opt-in live write; doorbell separately gated)
        if (cpRingGpuAddr != 0ULL && cpRptrWbGpuAddr != 0ULL && cpRingSizeBytes > 0u) {
            AMDGpuCpRingConfig cpCfg {};
            cpCfg.ringGpuAddr         = cpRingGpuAddr;
            cpCfg.wbRptrGpuAddr       = cpRptrWbGpuAddr;
            cpCfg.ringSizeBytes       = cpRingSizeBytes;
            cpCfg.doorbellDwordOffset = doorbellDwordOffset;
            cpCfg.enableRptrWriteback = true;

            AMDGpuCpRingProgram cpProg {};
            const AMDGpuM6StatusCode buildCp = amdgpuBuildCpRingConfig(cpCfg, &cpProg);
            if (buildCp == kM6Ok) {
                (void)amdgpuInitCpGfx0Ring(
                    fArgs.cpLive ? mmioOps : nullptr,
                    &fRegs,
                    &cpProg,
                    fArgs.cpDoorbellEn,
                    !fArgs.cpLive,
                    &fStatus);
            } else {
                fStatus.lastCpStatus = buildCp;
            }
        }

        // 3. Opt-in MSI + IH ring scaffolding
        if (fArgs.enableMsi && fRegs.osssysValid) {
            (void)fMsi.start(owner, pci, workLoop, &fRegs, mmioOps, fArgs.ihLive, &fStatus);
        }

        publishTelemetry(owner);
    }

    bool handleFilterTopHalf() { return fMsi.filterTopHalf(); }
    void handleActionBottomHalf() { fMsi.drainIhRing(); }

    void copyStatus(AMDGpuM6StatusOut *out) {
        if (!out) return;
        fMsi.snapshotStats(&fStatus);
        *out = fStatus;
    }

    void publishTelemetry(IOService *owner) {
        if (!owner) return;
        fMsi.snapshotStats(&fStatus);
        owner->setProperty("M6Flags", static_cast<uint64_t>(fStatus.m6Flags), 32);
        owner->setProperty("M6GfxGen", static_cast<uint64_t>(fStatus.activeGfxGen), 32);
        owner->setProperty("M6LastVmStatus", static_cast<uint64_t>(static_cast<int64_t>(fStatus.lastVmStatus)), 32);
        owner->setProperty("M6LastCpStatus", static_cast<uint64_t>(static_cast<int64_t>(fStatus.lastCpStatus)), 32);
        owner->setProperty("M6LastIhStatus", static_cast<uint64_t>(static_cast<int64_t>(fStatus.lastIhStatus)), 32);
        owner->setProperty("M6VmPtBasePhys", fStatus.vmPtBasePhys, 64);
        owner->setProperty("M6VmCtx0CntlStaged", static_cast<uint64_t>(fStatus.vmCtx0CntlStaged), 32);
        owner->setProperty("M6CpRb0CntlStaged", static_cast<uint64_t>(fStatus.cpRb0CntlStaged), 32);
        owner->setProperty("M6MsiIndex", static_cast<uint64_t>(fStatus.msiIndex), 32);
        owner->setProperty("M6MsiCount", static_cast<uint64_t>(fStatus.msiInterruptCount), 32);
        owner->setProperty("M6IhRptrBytes", static_cast<uint64_t>(fStatus.ihRptrBytes), 32);
        owner->setProperty("M6VmInvPolls", static_cast<uint64_t>(fStatus.vmInvalidatePolls), 32);
    }

    void stop() {
        fMsi.stopAndCleanup();
    }

private:
    AMDGpuM6BootArgs  fArgs {};
    AMDGpuHwInitRegs  fRegs {};
    AMDGpuM6StatusOut fStatus {};
    AMDGPUMsiScaffold fMsi {};
};

#endif // AMDGPU_MSI_SCAFFOLD_HPP
