// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include "AMDGPUBringup.hpp"
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>

#define super IOService
OSDefineMetaClassAndStructors(AMDGPUBringup, IOService)

// Discovery reads the top 64 KiB of VRAM (README: stage 2).
static constexpr uint64_t kIpDiscoveryTmrOffset     = 64ULL * 1024ULL;
// Shadow GART: 128 MiB aperture = 256 KiB of 8-byte PTEs (README: stage 4 / M2).
// Base 0 means the aperture is placed after VRAM, aligned to 256 MiB (see initStage4Allocator).
static constexpr uint64_t kGartDefaultApertureBase  = 0ULL;
static constexpr uint64_t kGartDefaultApertureSize  = 128ULL * 1024ULL * 1024ULL;

bool AMDGPUBringup::init(OSDictionary *dict) {
    if (!super::init(dict)) return false;
    bzero(&fInfo, sizeof(fInfo));
    bzero(&fIpDiscovery, sizeof(fIpDiscovery));
    bzero(&fFwStatus, sizeof(fFwStatus));
    bzero(fBoSlots, sizeof(fBoSlots));
    bzero(&fGfxRingBuf, sizeof(fGfxRingBuf));
    bzero(&fGfxWbBuf, sizeof(fGfxWbBuf));
    fVramAlloc.reset();
    fGartAlloc.reset();
    fGfxRing.reset();

    fSmnLock  = IOLockAlloc();
    fBoLock   = IOLockAlloc();
    fRingLock = IOLockAlloc();
    if (!fSmnLock || !fBoLock || !fRingLock) {
        if (fRingLock) { IOLockFree(fRingLock); fRingLock = nullptr; }
        if (fBoLock)   { IOLockFree(fBoLock);   fBoLock   = nullptr; }
        if (fSmnLock)  { IOLockFree(fSmnLock);  fSmnLock  = nullptr; }
        return false;
    }
    return true;
}

const AMDGpuDeviceEntry *AMDGPUBringup::lookupDevice(uint16_t devId) const {
    return amdgpuFindDeviceEntry(kAMDVendorID, devId);
}

IOService *AMDGPUBringup::probe(IOService *provider, SInt32 *score) {
    uint32_t enabled = 0;
    if (!PE_parse_boot_argn("amdgpu_enable", &enabled, sizeof(enabled)) || enabled == 0) {
        return nullptr; // Dormant unless explicitly enabled via boot-arg
    }

    auto *pci = OSDynamicCast(IOPCIDevice, provider);
    if (!pci) return nullptr;

    uint16_t vendor = pci->configRead16(kIOPCIConfigVendorID);
    if (vendor != kAMDVendorID) return nullptr;

    return super::probe(provider, score);
}

IOReturn AMDGPUBringup::newUserClient(task_t owningTask, void *securityID,
                                      UInt32 type, IOUserClient **handler) {
    if (type != 0) return kIOReturnBadArgument;
    if (!handler) return kIOReturnBadArgument;
    auto *uc = OSTypeAlloc(AMDGPUBringupUserClient);
    if (!uc) return kIOReturnNoMemory;
    if (!uc->initWithTask(owningTask, securityID, type, nullptr)) {
        uc->release();
        return kIOReturnUnsupported;
    }
    if (!uc->attach(this)) {
        uc->release();
        return kIOReturnUnsupported;
    }
    if (!uc->start(this)) {
        uc->detach(this);
        uc->release();
        return kIOReturnUnsupported;
    }
    *handler = uc;
    return kIOReturnSuccess;
}

bool AMDGPUBringup::start(IOService *provider) {
    if (!super::start(provider)) return false;

    fPciDev = OSDynamicCast(IOPCIDevice, provider);
    if (!fPciDev) return false;

    PE_parse_boot_argn("amdgpu_stage", &fStage, sizeof(fStage));

    fInfo.vendorId    = fPciDev->configRead16(kIOPCIConfigVendorID);
    fInfo.deviceId    = fPciDev->configRead16(kIOPCIConfigDeviceID);
    fInfo.revisionId  = fPciDev->configRead8(kIOPCIConfigRevisionID);
    fInfo.activeStage = static_cast<uint16_t>(fStage);

    const auto *entry = lookupDevice(static_cast<uint16_t>(fInfo.deviceId));
    fInfo.family = entry ? entry->family : kFamilyUnknown;
    fInfo.isApu  = entry ? (entry->isApu ? 1 : 0) : 0;

    // Stage 0 (default): read-only PCI & BAR geometry inspection
    recordBarGeometry();

    // Stage 1 (opt-in): map BAR5 MMIO and read RCC_CONFIG_MEMSIZE
    if (fStage >= 1) {
        probeStage1Mmio();
    }

    // Stage 2 (opt-in): read top 64 KiB TMR (BAR0 direct or MM_INDEX indirect) + parse IP Discovery
    if (fStage >= 2) {
        probeStage2IpDiscovery();
    }

    // Stage 3 (opt-in): read-only SMN + MMIO PSP/SMU firmware status probe
    if (fStage >= 3) {
        probeStage3FwStatus();
    }

    // Stage 4 (opt-in): initialize safe VRAM arena & shadow GART BO allocator (zero GPU writes)
    if (fStage >= 4) {
        initStage4Allocator();
    }

    // Stage 5 (opt-in): initialize GART-backed PM4 command ring & fence tracker (dry-run by default)
    if (fStage >= 5) {
        initStage5Ring();
    }

    publishTelemetry();
    registerService();

    IOLog("AMDGPUBringup: dev=0x%04x rev=0x%02x stage=%u vram=%uMB ipBlocks=%u alloc=%u ringFlags=0x%x\n",
          fInfo.deviceId, fInfo.revisionId, fStage, fInfo.vramSizeMb,
          fIpDiscovery.totalBlocks, fAllocatorReady ? 1u : 0u, fRingFlags);
    return true;
}

void AMDGPUBringup::recordBarGeometry() {
    auto inspectBar = [&](uint8_t reg, uint64_t &physOut, uint64_t &sizeOut) {
        IODeviceMemory *mem = fPciDev->getDeviceMemoryWithRegister(reg);
        if (mem) {
            physOut = mem->getPhysicalAddress();
            sizeOut = mem->getLength();
        }
    };

    inspectBar(kIOPCIConfigBaseAddress0, fInfo.bar0Phys, fInfo.bar0Size);
    inspectBar(kIOPCIConfigBaseAddress2, fBar2Phys, fBar2Size);
    inspectBar(kIOPCIConfigBaseAddress5, fInfo.bar5Phys, fInfo.bar5Size);
}

uint32_t AMDGPUBringup::readMmio32(uint32_t dwordReg) const {
    if (!fMmioBase || !fMmioMap) return 0xFFFFFFFFu;
    const uint64_t byteOffset = static_cast<uint64_t>(dwordReg) * 4ULL;
    if (byteOffset + 4 > fMmioMap->getLength()) return 0xFFFFFFFFu;
    return fMmioBase[dwordReg];
}

void AMDGPUBringup::writeMmio32(uint32_t dwordReg, uint32_t value) const {
    if (!fMmioBase || !fMmioMap) return;
    const uint64_t byteOffset = static_cast<uint64_t>(dwordReg) * 4ULL;
    const uint64_t mmioLen    = fMmioMap->getLength();
    if (mmioLen < 4ULL || byteOffset > mmioLen - 4ULL) return;
    fMmioBase[dwordReg] = value;
}

uint32_t AMDGPUBringup::readSmn32(uint32_t smnByteAddr) const {
    if (!fMmioBase || !fMmioMap || !fSmnLock) return 0xFFFFFFFFu;
    if (fFwStatus.pcieIndex2Reg == 0 || fFwStatus.pcieData2Reg == 0) return 0xFFFFFFFFu;

    const uint64_t idxByte  = static_cast<uint64_t>(fFwStatus.pcieIndex2Reg) * 4ULL;
    const uint64_t dataByte = static_cast<uint64_t>(fFwStatus.pcieData2Reg) * 4ULL;
    const uint64_t mmioLen  = fMmioMap->getLength();
    if (mmioLen < 4ULL || idxByte > mmioLen - 4ULL || dataByte > mmioLen - 4ULL) {
        return 0xFFFFFFFFu;
    }

    IOLockLock(fSmnLock);
    writeMmio32(fFwStatus.pcieIndex2Reg, smnByteAddr);
    const uint32_t val = readMmio32(fFwStatus.pcieData2Reg);
    IOLockUnlock(fSmnLock);
    return val;
}

bool AMDGPUBringup::ringDoorbell64(uint32_t doorbellDwordOffset, uint64_t value) const {
    if (!fDoorbellBase || !fDoorbellMap) return false;
    const uint64_t byteOffset = static_cast<uint64_t>(doorbellDwordOffset) * 4ULL;
    const uint64_t dbLen      = fDoorbellMap->getLength();
    if ((byteOffset & 7ULL) != 0ULL || dbLen < 8ULL || byteOffset > dbLen - 8ULL) {
        return false;
    }

    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    auto *db64 = reinterpret_cast<volatile uint64_t *>(
        reinterpret_cast<uintptr_t>(fDoorbellBase) + static_cast<uintptr_t>(byteOffset));
    *db64 = value;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return true;
}

bool AMDGPUBringup::readVramIndirect(uint64_t vramByteOffset, uint8_t *dst, size_t byteLen) const {
    if (!fMmioBase || !dst || (vramByteOffset & 3ULL) != 0 || (byteLen & 3ULL) != 0) {
        return false;
    }

    auto *out32 = reinterpret_cast<uint32_t *>(dst);
    const size_t dwordCount = byteLen / 4;
    uint32_t lastHi = 0xFFFFFFFFu;

    for (size_t i = 0; i < dwordCount; ++i) {
        const uint64_t pos = vramByteOffset + static_cast<uint64_t>(i) * 4ULL;
        const uint32_t hi  = static_cast<uint32_t>(pos >> 31); // bit 31 of MM_INDEX is VRAM select
        if (hi != lastHi) {
            writeMmio32(kMmMmIndexHi, hi);
            lastHi = hi;
        }
        writeMmio32(kMmMmIndex, static_cast<uint32_t>(pos) | kMmIndexVramMask);
        out32[i] = readMmio32(kMmMmData);
    }

    writeMmio32(kMmMmIndexHi, 0);
    return true;
}

bool AMDGPUBringup::readIpDiscoveryBlob(uint64_t vramRelOffset,
                                        uint8_t *dst,
                                        size_t byteLen,
                                        uint8_t *methodOut) {
    uint32_t forceIndirect = 0;
    PE_parse_boot_argn("amdgpu_force_indirect", &forceIndirect, sizeof(forceIndirect));

    const bool canDirectMap =
        (forceIndirect == 0) &&
        (fInfo.bar0Phys != 0) &&
        (vramRelOffset + byteLen <= fInfo.bar0Size);

    if (canDirectMap) {
        IOMemoryDescriptor *desc = IOMemoryDescriptor::withPhysicalAddress(
            static_cast<IOPhysicalAddress>(fInfo.bar0Phys + vramRelOffset),
            static_cast<IOByteCount>(byteLen),
            kIODirectionIn);
        if (desc) {
            IOMemoryMap *map = desc->map();
            if (map) {
                const auto *src = reinterpret_cast<const volatile uint32_t *>(map->getVirtualAddress());
                auto *out32     = reinterpret_cast<uint32_t *>(dst);
                for (size_t i = 0; i < byteLen / 4; ++i) {
                    out32[i] = src[i];
                }
                map->release();
                desc->release();
                *methodOut = kIpReadBar0Direct;
                return true;
            }
            desc->release();
        }
    }

    if (readVramIndirect(vramRelOffset, dst, byteLen)) {
        *methodOut = kIpReadMmIndexIndirect;
        return true;
    }

    *methodOut = kIpReadNone;
    return false;
}

void AMDGPUBringup::probeStage1Mmio() {
    fPciDev->setMemoryEnable(true);
    fMmioMap = fPciDev->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress5);
    if (!fMmioMap) {
        setProperty("Stage1Error", "Failed to map BAR5 MMIO");
        return;
    }

    fMmioBase = reinterpret_cast<volatile uint32_t *>(fMmioMap->getVirtualAddress());
    uint32_t memsizeMB = readMmio32(kMmRccConfigMemsize);
    if (memsizeMB != 0xFFFFFFFFu && memsizeMB > 0 && memsizeMB <= 65536) {
        fInfo.vramSizeMb = memsizeMB;
    }
}

void AMDGPUBringup::probeStage2IpDiscovery() {
    if (fInfo.vramSizeMb == 0) {
        setProperty("Stage2Error", "VRAMSizeMB is 0; cannot locate top-of-VRAM IP Discovery TMR");
        return;
    }

    const uint64_t vramBytes = static_cast<uint64_t>(fInfo.vramSizeMb) * 1024ULL * 1024ULL;
    if (vramBytes < kIpDiscoveryTmrOffset) {
        setProperty("Stage2Error", "VRAM smaller than 64 KiB TMR offset");
        return;
    }

    auto *blob = static_cast<uint8_t *>(IOMalloc(static_cast<vm_size_t>(kIpDiscoveryTmrOffset)));
    if (!blob) {
        setProperty("Stage2Error", "Failed to allocate 64 KiB IP Discovery staging buffer");
        return;
    }

    uint8_t readMethod = kIpReadNone;
    const uint64_t relOffset = vramBytes - kIpDiscoveryTmrOffset;
    if (!readIpDiscoveryBlob(relOffset, blob, static_cast<size_t>(kIpDiscoveryTmrOffset), &readMethod)) {
        IOFree(blob, static_cast<vm_size_t>(kIpDiscoveryTmrOffset));
        setProperty("Stage2Error", "Both BAR0 direct and MM_INDEX indirect VRAM reads failed");
        return;
    }

    const AMDGpuIpParseStatus status =
        amdgpuParseIpDiscovery(blob, static_cast<size_t>(kIpDiscoveryTmrOffset), &fIpDiscovery);
    fIpDiscovery.readMethod = readMethod;
    fInfo.ipDiscoveryMagic  = fIpDiscovery.binarySignature;

    IOFree(blob, static_cast<vm_size_t>(kIpDiscoveryTmrOffset));

    setProperty("IPDiscoveryParseStatus", static_cast<uint64_t>(static_cast<int64_t>(status)), 32);
    setProperty("IPDiscoveryMatched", fInfo.ipDiscoveryMagic == kIpDiscoverySignature);
}

void AMDGPUBringup::probeStage3FwStatus() {
    amdgpuInitFwStatusLayout(&fIpDiscovery,
                             static_cast<AMDGpuFamily>(fInfo.family),
                             fStage,
                             &fFwStatus);
    fFwStatus.probeFlags |= kFwFlagProbed;

    if (!fMmioBase || !fMmioMap) {
        setProperty("Stage3Error", "BAR5 MMIO not mapped; cannot read PSP/SMU status");
        return;
    }
    fFwStatus.probeFlags |= kFwFlagMmioAvailable;

    if (fFwStatus.mp0Major != 0) {
        fFwStatus.mp0C2pMsg33 = readMmio32(fFwStatus.mp0BaseDword + kMp0C2pMsg33Offset);
        fFwStatus.mp0C2pMsg35 = readMmio32(fFwStatus.mp0BaseDword + kMp0C2pMsg35Offset);
        fFwStatus.mp0C2pMsg81 = readMmio32(fFwStatus.mp0BaseDword + kMp0C2pMsg81Offset);
    }

    if (fFwStatus.mp1Major != 0) {
        fFwStatus.mp1C2pMsg82 = readMmio32(fFwStatus.mp1BaseDword + kMp1C2pMsg82Offset);
        fFwStatus.mp1C2pMsg90 = readMmio32(fFwStatus.mp1BaseDword + kMp1C2pMsg90Offset);
    }

    uint32_t allowApuSmn = 0;
    PE_parse_boot_argn("amdgpu_allow_apu_smn", &allowApuSmn, sizeof(allowApuSmn));

    if (fInfo.isApu != 0 && allowApuSmn == 0) {
        fFwStatus.probeFlags |= kFwFlagSmnSkippedApu;
    } else {
        fFwStatus.probeFlags |= kFwFlagSmnAttempted;
        fFwStatus.smnMp1FwFlags = readSmn32(fFwStatus.smnMp1FwFlagsAddr);
        fFwStatus.smnMp1PubCtrl = readSmn32(fFwStatus.smnMp1PubCtrlAddr);
    }

    amdgpuDecodeFwStatusFlags(&fFwStatus);
}

void AMDGPUBringup::initStage4Allocator() {
    IOLockLock(fBoLock);

    const uint64_t totalVramBytes = static_cast<uint64_t>(fInfo.vramSizeMb) * 1024ULL * 1024ULL;
    uint64_t vramStart = 0ULL;
    uint64_t vramSize  = 0ULL;
    amdgpuComputeSafeVramArena(totalVramBytes, &vramStart, &vramSize);
    fVramAlloc.init(vramStart, vramSize);

    uint64_t gartBase = kGartDefaultApertureBase;
    if (totalVramBytes > gartBase) {
        gartBase = amdgpuAlignUp(totalVramBytes, 256ULL * 1024ULL * 1024ULL);
    }
    const uint64_t gartSize = kGartDefaultApertureSize;
    const uint32_t pteCount = static_cast<uint32_t>(gartSize / kGpuPageSize);
    const size_t   pteBytes = static_cast<size_t>(pteCount) * sizeof(uint64_t); // 256 KiB

    fGartTableDesc = IOBufferMemoryDescriptor::withOptions(
        kIODirectionInOut | kIOMemoryPhysicallyContiguous,
        static_cast<vm_size_t>(pteBytes),
        static_cast<vm_offset_t>(kGpuPageSize));

    if (!fGartTableDesc) {
        IOLockUnlock(fBoLock);
        setProperty("Stage4Error", "Failed to allocate 256 KiB contiguous shadow GART page table");
        return;
    }

    if (fGartTableDesc->prepare(kIODirectionInOut) != kIOReturnSuccess) {
        fGartTableDesc->release();
        fGartTableDesc = nullptr;
        IOLockUnlock(fBoLock);
        setProperty("Stage4Error", "Failed to wire shadow GART page table");
        return;
    }

    IOByteCount segLen = 0;
    fGartTablePhysAddr = fGartTableDesc->getPhysicalSegment(0, &segLen);
    fGartTableCpu      = static_cast<uint64_t *>(fGartTableDesc->getBytesNoCopy());

    if (!fGartTableCpu || fGartTablePhysAddr == 0ULL || segLen < pteBytes) {
        fGartTableDesc->complete(kIODirectionInOut);
        fGartTableDesc->release();
        fGartTableDesc     = nullptr;
        fGartTableCpu      = nullptr;
        fGartTablePhysAddr = 0ULL;
        IOLockUnlock(fBoLock);
        setProperty("Stage4Error", "Shadow GART page table physical segment non-contiguous or invalid");
        return;
    }

    bzero(fGartTableCpu, pteBytes);
    fGartPteCount   = pteCount;
    fActiveGartPtes = 0u;
    fGartAlloc.init(gartBase, gartSize);
    fAllocatorReady = true;

    IOLockUnlock(fBoLock);
}

bool AMDGPUBringup::allocKernelGartBuf(uint64_t sizeBytes, AMDGpuKernelGartBuf *out) {
    if (!out || sizeBytes == 0ULL) return false;
    bzero(out, sizeof(*out));

    const uint64_t alignedSize = amdgpuAlignUp(sizeBytes, kGpuPageSize);
    if (alignedSize == 0ULL) return false;
    const uint32_t pageCount = static_cast<uint32_t>(alignedSize / kGpuPageSize);

    IOLockLock(fBoLock);
    if (!fAllocatorReady || !fGartTableCpu) {
        IOLockUnlock(fBoLock);
        return false;
    }

    uint64_t gpuAddr = 0ULL;
    if (!fGartAlloc.alloc(alignedSize, kGpuPageSize, &gpuAddr)) {
        IOLockUnlock(fBoLock);
        return false;
    }

    const uint32_t firstPage = static_cast<uint32_t>((gpuAddr - fGartAlloc.base()) / kGpuPageSize);
    if (firstPage + pageCount > fGartPteCount) {
        fGartAlloc.freeRange(gpuAddr, alignedSize);
        IOLockUnlock(fBoLock);
        return false;
    }

    IOBufferMemoryDescriptor *desc = IOBufferMemoryDescriptor::withOptions(
        kIODirectionInOut | kIOMemoryPhysicallyContiguous,
        static_cast<vm_size_t>(alignedSize),
        static_cast<vm_offset_t>(kGpuPageSize));
    if (!desc) {
        fGartAlloc.freeRange(gpuAddr, alignedSize);
        IOLockUnlock(fBoLock);
        return false;
    }

    if (desc->prepare(kIODirectionInOut) != kIOReturnSuccess) {
        desc->release();
        fGartAlloc.freeRange(gpuAddr, alignedSize);
        IOLockUnlock(fBoLock);
        return false;
    }

    IOByteCount segLen = 0;
    const addr64_t phys = desc->getPhysicalSegment(0, &segLen);
    void *cpuPtr        = desc->getBytesNoCopy();
    if (!cpuPtr || phys == 0ULL || segLen < alignedSize) {
        desc->complete(kIODirectionInOut);
        desc->release();
        fGartAlloc.freeRange(gpuAddr, alignedSize);
        IOLockUnlock(fBoLock);
        return false;
    }

    bzero(cpuPtr, static_cast<size_t>(alignedSize));
    const auto family = static_cast<AMDGpuFamily>(fInfo.family);
    for (uint32_t p = 0; p < pageCount; ++p) {
        fGartTableCpu[firstPage + p] =
            amdgpuEncodeGartPte(phys + static_cast<uint64_t>(p) * kGpuPageSize, family);
    }
    fActiveGartPtes += pageCount;

    out->desc          = desc;
    out->cpuPtr        = cpuPtr;
    out->gpuAddr       = gpuAddr;
    out->physAddr      = phys;
    out->alignedSize   = alignedSize;
    out->gartFirstPage = firstPage;
    out->pageCount     = pageCount;

    IOLockUnlock(fBoLock);
    return true;
}

void AMDGPUBringup::freeKernelGartBuf(AMDGpuKernelGartBuf *buf) {
    if (!buf || !buf->desc || !fBoLock) return;

    IOLockLock(fBoLock);
    if (fGartTableCpu && buf->gartFirstPage + buf->pageCount <= fGartPteCount) {
        for (uint32_t p = 0; p < buf->pageCount; ++p) {
            if (fGartTableCpu[buf->gartFirstPage + p] != 0ULL) {
                fGartTableCpu[buf->gartFirstPage + p] = 0ULL;
                if (fActiveGartPtes > 0u) --fActiveGartPtes;
            }
        }
    }
    if (fAllocatorReady && buf->alignedSize > 0ULL) {
        fGartAlloc.freeRange(buf->gpuAddr, buf->alignedSize);
    }
    buf->desc->complete(kIODirectionInOut);
    buf->desc->release();
    bzero(buf, sizeof(*buf));
    IOLockUnlock(fBoLock);
}

void AMDGPUBringup::initStage5Ring() {
    IOLockLock(fRingLock);

    if (!fAllocatorReady) {
        IOLockUnlock(fRingLock);
        setProperty("Stage5Error", "Stage 4 allocator not ready; cannot create GART-backed PM4 ring");
        return;
    }

    if (!allocKernelGartBuf(kGfxRingSizeBytes, &fGfxRingBuf)) {
        IOLockUnlock(fRingLock);
        setProperty("Stage5Error", "Failed to allocate 64 KiB GART-backed GFX0 PM4 ring buffer");
        return;
    }

    if (!allocKernelGartBuf(kGpuPageSize, &fGfxWbBuf)) {
        freeKernelGartBuf(&fGfxRingBuf);
        IOLockUnlock(fRingLock);
        setProperty("Stage5Error", "Failed to allocate 4 KiB GART-backed WB/fence page");
        return;
    }

    const uint32_t dbDwordOff =
        amdgpuDefaultGfxDoorbellDwordOffset(static_cast<AMDGpuFamily>(fInfo.family));

    if (!fGfxRing.init(static_cast<uint32_t *>(fGfxRingBuf.cpuPtr),
                       kGfxRingSizeDwords,
                       fGfxRingBuf.gpuAddr,
                       static_cast<volatile uint64_t *>(fGfxWbBuf.cpuPtr),
                       fGfxWbBuf.gpuAddr,
                       dbDwordOff)) {
        freeKernelGartBuf(&fGfxWbBuf);
        freeKernelGartBuf(&fGfxRingBuf);
        IOLockUnlock(fRingLock);
        setProperty("Stage5Error", "Failed to initialize AMDGpuPm4Ring state");
        return;
    }

    fRingFlags = kRingFlagReady | kRingFlagDryRunMode;

    // Hardware BAR2 doorbell is strictly opt-in until CP/GFX ring registers are live
    uint32_t hwDoorbell = 0u;
    PE_parse_boot_argn("amdgpu_ring_hw_doorbell", &hwDoorbell, sizeof(hwDoorbell));

    if (hwDoorbell != 0u) {
        fDoorbellMap = fPciDev->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress2);
        const uint64_t dbByteEnd = static_cast<uint64_t>(dbDwordOff) * 4ULL + 8ULL;
        if (fDoorbellMap && fDoorbellMap->getLength() >= dbByteEnd) {
            fDoorbellBase = reinterpret_cast<volatile uint32_t *>(fDoorbellMap->getVirtualAddress());
            fRingFlags = kRingFlagReady | kRingFlagHwDoorbell;
        } else {
            if (fDoorbellMap) {
                fDoorbellMap->release();
                fDoorbellMap = nullptr;
            }
            setProperty("Stage5DoorbellNote", "BAR2 doorbell unavailable or too small; falling back to dry-run");
        }
    }

    IOLockUnlock(fRingLock);
}

void AMDGPUBringup::teardownRing() {
    if (!fRingLock) return;
    IOLockLock(fRingLock);

    if (fDoorbellMap) {
        fDoorbellMap->release();
        fDoorbellMap  = nullptr;
        fDoorbellBase = nullptr;
    }
    fGfxRing.reset();
    fRingFlags = 0u;
    freeKernelGartBuf(&fGfxWbBuf);
    freeKernelGartBuf(&fGfxRingBuf);

    IOLockUnlock(fRingLock);
}

void AMDGPUBringup::releaseSlotLocked(AMDGpuBoSlot &slot) {
    if (!slot.inUse) return;

    if (slot.domain == kBoDomainGart) {
        if (fGartTableCpu && slot.gartFirstPage + slot.pageCount <= fGartPteCount) {
            for (uint32_t p = 0; p < slot.pageCount; ++p) {
                if (fGartTableCpu[slot.gartFirstPage + p] != 0ULL) {
                    fGartTableCpu[slot.gartFirstPage + p] = 0ULL;
                    if (fActiveGartPtes > 0u) --fActiveGartPtes;
                }
            }
        }
        fGartAlloc.freeRange(slot.gpuAddr, slot.alignedSize);
        if (slot.sysMemDesc) {
            slot.sysMemDesc->complete(kIODirectionInOut);
            slot.sysMemDesc->release();
            slot.sysMemDesc = nullptr;
        }
    } else if (slot.domain == kBoDomainVram) {
        fVramAlloc.freeRange(slot.gpuAddr, slot.alignedSize);
    }

    bzero(&slot, sizeof(slot));
    if (fActiveBoCount > 0u) --fActiveBoCount;
}

void AMDGPUBringup::teardownAllocator() {
    if (!fBoLock) return;
    IOLockLock(fBoLock);

    for (uint32_t i = 0; i < kMaxActiveBos; ++i) {
        if (fBoSlots[i].inUse) {
            releaseSlotLocked(fBoSlots[i]);
        }
    }

    if (fGartTableDesc) {
        fGartTableDesc->complete(kIODirectionInOut);
        fGartTableDesc->release();
        fGartTableDesc = nullptr;
    }
    fGartTableCpu      = nullptr;
    fGartTablePhysAddr = 0ULL;
    fGartPteCount      = 0u;
    fActiveGartPtes    = 0u;
    fAllocatorReady    = false;
    fVramAlloc.reset();
    fGartAlloc.reset();

    IOLockUnlock(fBoLock);
}

IOReturn AMDGPUBringup::allocBoForClient(void *ownerClient,
                                         const AMDGpuAllocBoIn *in,
                                         AMDGpuAllocBoOut *out) {
    if (!ownerClient || !in || !out) return kIOReturnBadArgument;
    if (in->sizeBytes == 0ULL || in->sizeBytes > kMaxSingleBoSizeBytes) {
        return kIOReturnBadArgument;
    }
    if (in->domain != kBoDomainGart && in->domain != kBoDomainVram) {
        return kIOReturnBadArgument;
    }

    const uint64_t alignedSize = amdgpuAlignUp(in->sizeBytes, kGpuPageSize);
    if (alignedSize == 0ULL || alignedSize > kMaxSingleBoSizeBytes) {
        return kIOReturnBadArgument;
    }
    const uint32_t pageCount = static_cast<uint32_t>(alignedSize / kGpuPageSize);

    IOLockLock(fBoLock);
    if (!fAllocatorReady) {
        IOLockUnlock(fBoLock);
        return kIOReturnNotReady;
    }

    int32_t freeIdx = -1;
    for (uint32_t i = 0; i < kMaxActiveBos; ++i) {
        if (!fBoSlots[i].inUse) {
            freeIdx = static_cast<int32_t>(i);
            break;
        }
    }
    if (freeIdx < 0) {
        IOLockUnlock(fBoLock);
        return kIOReturnNoSpace;
    }

    AMDGpuBoSlot &slot = fBoSlots[freeIdx];
    bzero(&slot, sizeof(slot));

    if (in->domain == kBoDomainGart) {
        uint64_t gpuAddr = 0ULL;
        if (!fGartAlloc.alloc(alignedSize, kGpuPageSize, &gpuAddr)) {
            IOLockUnlock(fBoLock);
            return kIOReturnNoMemory;
        }

        const uint32_t firstPage = static_cast<uint32_t>((gpuAddr - fGartAlloc.base()) / kGpuPageSize);
        if (firstPage + pageCount > fGartPteCount) {
            fGartAlloc.freeRange(gpuAddr, alignedSize);
            IOLockUnlock(fBoLock);
            return kIOReturnNoMemory;
        }

        IOBufferMemoryDescriptor *desc = IOBufferMemoryDescriptor::withOptions(
            kIODirectionInOut | kIOMemoryKernelUserShared,
            static_cast<vm_size_t>(alignedSize),
            static_cast<vm_offset_t>(kGpuPageSize));
        if (!desc) {
            fGartAlloc.freeRange(gpuAddr, alignedSize);
            IOLockUnlock(fBoLock);
            return kIOReturnNoMemory;
        }

        if (desc->prepare(kIODirectionInOut) != kIOReturnSuccess) {
            desc->release();
            fGartAlloc.freeRange(gpuAddr, alignedSize);
            IOLockUnlock(fBoLock);
            return kIOReturnNoMemory;
        }

        if ((in->flags & kBoFlagZeroInit) != 0u) {
            void *cpuPtr = desc->getBytesNoCopy();
            if (cpuPtr) bzero(cpuPtr, static_cast<size_t>(alignedSize));
        }

        uint32_t pageIdx = 0u;
        uint64_t firstPhys = 0ULL;
        IOByteCount offset = 0;
        const auto family = static_cast<AMDGpuFamily>(fInfo.family);

        while (offset < static_cast<IOByteCount>(alignedSize) && pageIdx < pageCount) {
            IOByteCount segLen = 0;
            const addr64_t segPhys = desc->getPhysicalSegment(offset, &segLen);
            if (segPhys == 0ULL || segLen == 0) {
                break;
            }
            if (firstPhys == 0ULL) firstPhys = segPhys;

            IOByteCount consumed = 0;
            while (consumed < segLen && pageIdx < pageCount) {
                const uint64_t pagePhys = segPhys + consumed;
                fGartTableCpu[firstPage + pageIdx] = amdgpuEncodeGartPte(pagePhys, family);
                ++pageIdx;
                consumed += kGpuPageSize;
            }
            offset += segLen;
        }

        if (pageIdx != pageCount) {
            for (uint32_t p = 0; p < pageIdx; ++p) {
                fGartTableCpu[firstPage + p] = 0ULL;
            }
            desc->complete(kIODirectionInOut);
            desc->release();
            fGartAlloc.freeRange(gpuAddr, alignedSize);
            IOLockUnlock(fBoLock);
            return kIOReturnInternalError;
        }

        fActiveGartPtes   += pageCount;
        slot.inUse         = true;
        slot.handle        = fNextBoHandle++;
        if (fNextBoHandle == 0u) fNextBoHandle = 1u;
        slot.domain        = kBoDomainGart;
        slot.boFlags       = (in->flags & (kBoFlagCpuAccess | kBoFlagZeroInit)) | kBoFlagMappable;
        slot.alignedSize   = alignedSize;
        slot.gpuAddr       = gpuAddr;
        slot.firstPhysAddr = firstPhys;
        slot.pageCount     = pageCount;
        slot.gartFirstPage = firstPage;
        slot.sysMemDesc    = desc;
        slot.ownerClient   = ownerClient;
        ++fActiveBoCount;
    } else {
        if (fVramAlloc.totalSize() == 0ULL) {
            IOLockUnlock(fBoLock);
            return kIOReturnNoMemory;
        }

        uint64_t vramOffset = 0ULL;
        if (!fVramAlloc.alloc(alignedSize, kGpuPageSize, &vramOffset)) {
            IOLockUnlock(fBoLock);
            return kIOReturnNoMemory;
        }

        const bool bar0Covers =
            (fInfo.bar0Phys != 0ULL) &&
            (vramOffset + alignedSize <= fInfo.bar0Size);

        slot.inUse         = true;
        slot.handle        = fNextBoHandle++;
        if (fNextBoHandle == 0u) fNextBoHandle = 1u;
        slot.domain        = kBoDomainVram;
        slot.boFlags       = (in->flags & kBoFlagCpuAccess) | (bar0Covers ? kBoFlagMappable : 0u);
        slot.alignedSize   = alignedSize;
        slot.gpuAddr       = vramOffset;
        slot.firstPhysAddr = bar0Covers ? (fInfo.bar0Phys + vramOffset) : 0ULL;
        slot.pageCount     = pageCount;
        slot.gartFirstPage = 0u;
        slot.sysMemDesc    = nullptr;
        slot.ownerClient   = ownerClient;
        ++fActiveBoCount;
    }

    out->handle        = slot.handle;
    out->domain        = slot.domain;
    out->alignedSize   = slot.alignedSize;
    out->gpuAddr       = slot.gpuAddr;
    out->firstPhysAddr = slot.firstPhysAddr;
    out->pageCount     = slot.pageCount;
    out->boFlags       = slot.boFlags;

    IOLockUnlock(fBoLock);
    return kIOReturnSuccess;
}

IOReturn AMDGPUBringup::freeBoForClient(void *ownerClient, uint32_t handle) {
    if (!ownerClient || handle == 0u) return kIOReturnBadArgument;

    IOLockLock(fBoLock);
    for (uint32_t i = 0; i < kMaxActiveBos; ++i) {
        if (fBoSlots[i].inUse &&
            fBoSlots[i].handle == handle &&
            fBoSlots[i].ownerClient == ownerClient) {
            releaseSlotLocked(fBoSlots[i]);
            IOLockUnlock(fBoLock);
            return kIOReturnSuccess;
        }
    }
    IOLockUnlock(fBoLock);
    return kIOReturnNotFound;
}

void AMDGPUBringup::releaseClientBos(void *ownerClient) {
    if (!ownerClient || !fBoLock) return;

    IOLockLock(fBoLock);
    for (uint32_t i = 0; i < kMaxActiveBos; ++i) {
        if (fBoSlots[i].inUse && fBoSlots[i].ownerClient == ownerClient) {
            releaseSlotLocked(fBoSlots[i]);
        }
    }
    IOLockUnlock(fBoLock);
}

IOReturn AMDGPUBringup::retainBoMemoryForClient(void *ownerClient,
                                                uint32_t handle,
                                                IOOptionBits *options,
                                                IOMemoryDescriptor **memoryOut) {
    if (!ownerClient || handle == 0u || !memoryOut) return kIOReturnBadArgument;
    *memoryOut = nullptr;

    IOLockLock(fBoLock);
    for (uint32_t i = 0; i < kMaxActiveBos; ++i) {
        const AMDGpuBoSlot &slot = fBoSlots[i];
        if (!slot.inUse || slot.handle != handle || slot.ownerClient != ownerClient) {
            continue;
        }

        if (slot.domain == kBoDomainGart && slot.sysMemDesc) {
            slot.sysMemDesc->retain();
            *memoryOut = slot.sysMemDesc;
            IOLockUnlock(fBoLock);
            return kIOReturnSuccess;
        }

        if (slot.domain == kBoDomainVram &&
            (slot.boFlags & kBoFlagMappable) != 0u &&
            slot.firstPhysAddr != 0ULL) {
            IOMemoryDescriptor *vramDesc = IOMemoryDescriptor::withPhysicalAddress(
                static_cast<IOPhysicalAddress>(slot.firstPhysAddr),
                static_cast<IOByteCount>(slot.alignedSize),
                kIODirectionInOut);
            IOLockUnlock(fBoLock);
            if (!vramDesc) return kIOReturnNoMemory;
            if (options) *options |= kIOMapWriteCombineCache;
            *memoryOut = vramDesc;
            return kIOReturnSuccess;
        }

        IOLockUnlock(fBoLock);
        return kIOReturnUnsupported;
    }

    IOLockUnlock(fBoLock);
    return kIOReturnNotFound;
}

IOReturn AMDGPUBringup::submitCsForClient(void *ownerClient,
                                          const AMDGpuSubmitCsIn *in,
                                          AMDGpuSubmitCsOut *out) {
    if (!ownerClient || !in || !out) return kIOReturnBadArgument;
    if (in->ringId != kRingIdGfx0) return kIOReturnUnsupported;
    bzero(out, sizeof(*out));

    // Lock ordering: fRingLock -> fBoLock (fBoLock never acquires fRingLock)
    IOLockLock(fRingLock);
    if (!fGfxRing.isReady() || (fRingFlags & kRingFlagReady) == 0u) {
        IOLockUnlock(fRingLock);
        return kIOReturnNotReady;
    }

    uint64_t ibGpuAddr = 0ULL;
    const bool hasIb = (in->ibBoHandle != 0u);
    if (hasIb) {
        if (in->ibDwordCount == 0u ||
            in->ibDwordCount > kPm4MaxIbDwords ||
            (in->ibByteOffset & 3u) != 0u) {
            IOLockUnlock(fRingLock);
            return kIOReturnBadArgument;
        }

        const uint64_t ibByteLen = static_cast<uint64_t>(in->ibDwordCount) * 4ULL;
        const uint64_t ibEnd     = static_cast<uint64_t>(in->ibByteOffset) + ibByteLen;

        bool foundBo = false;
        bool boundsOk = false;

        IOLockLock(fBoLock);
        for (uint32_t i = 0; i < kMaxActiveBos; ++i) {
            const AMDGpuBoSlot &slot = fBoSlots[i];
            if (slot.inUse && slot.handle == in->ibBoHandle && slot.ownerClient == ownerClient) {
                foundBo = true;
                if (ibEnd <= slot.alignedSize) {
                    ibGpuAddr = slot.gpuAddr + static_cast<uint64_t>(in->ibByteOffset);
                    boundsOk  = true;
                }
                break;
            }
        }
        IOLockUnlock(fBoLock);

        if (!foundBo) {
            IOLockUnlock(fRingLock);
            return kIOReturnNotFound;
        }
        if (!boundsOk) {
            IOLockUnlock(fRingLock);
            return kIOReturnBadArgument;
        }
    } else if (in->ibDwordCount != 0u || in->ibByteOffset != 0u) {
        IOLockUnlock(fRingLock);
        return kIOReturnBadArgument;
    }

    const uint64_t wptrBefore = fGfxRing.wptr();
    const uint64_t fenceSeq   = fGfxRing.allocateFenceSeq();

    if (hasIb) {
        if (!fGfxRing.emitIndirectBuffer(ibGpuAddr, in->ibDwordCount, 0u)) {
            IOLockUnlock(fRingLock);
            return kIOReturnInternalError;
        }
    } else {
        fGfxRing.emitNop(1u);
    }

    uint32_t outFlags = 0u;
    const bool useReleaseMem = (in->flags & kCsFlagUseReleaseMem) != 0u;
    if (useReleaseMem) {
        fGfxRing.emitFenceReleaseMem64(fenceSeq);
        outFlags |= kCsOutFlagUsedReleaseMem;
    } else {
        fGfxRing.emitFenceWriteData64(fenceSeq);
    }

    // Pad submission to 8-dword (32-byte) GFX ring alignment
    fGfxRing.padToAlign(kPm4RingAlignDwords);
    fGfxRing.publishWptrPoll();
    __atomic_thread_fence(__ATOMIC_SEQ_CST);

    const uint64_t wptrAfter = fGfxRing.wptr();
    const bool hwMode =
        ((fRingFlags & kRingFlagHwDoorbell) != 0u) &&
        ((in->flags & kCsFlagDryRunOnly) == 0u);

    if (hwMode) {
        if (ringDoorbell64(fGfxRing.doorbellDwordOffset(), wptrAfter)) {
            outFlags |= kCsOutFlagDoorbellRung;
        } else {
            fGfxRing.completeDryRun(fenceSeq);
            outFlags |= kCsOutFlagDryRunCompleted;
        }
    } else {
        fGfxRing.completeDryRun(fenceSeq);
        outFlags |= kCsOutFlagDryRunCompleted;
    }

    out->fenceSeq       = fenceSeq;
    out->ringWptrBefore = wptrBefore;
    out->ringWptrAfter  = wptrAfter;
    out->dwordsEmitted  = static_cast<uint32_t>(wptrAfter - wptrBefore);
    out->submitFlags    = outFlags;

    IOLockUnlock(fRingLock);
    return kIOReturnSuccess;
}

IOReturn AMDGPUBringup::waitFenceForClient(const AMDGpuWaitFenceIn *in,
                                           AMDGpuWaitFenceOut *out) {
    if (!in || !out) return kIOReturnBadArgument;
    if (in->ringId != kRingIdGfx0) return kIOReturnUnsupported;
    bzero(out, sizeof(*out));

    IOLockLock(fRingLock);
    if (!fGfxRing.isReady() || (fRingFlags & kRingFlagReady) == 0u) {
        IOLockUnlock(fRingLock);
        return kIOReturnNotReady;
    }

    const uint32_t ringFlags    = fRingFlags;
    const uint64_t maxSubmitted = fGfxRing.lastSubmittedFence();
    uint64_t completed          = fGfxRing.readCompletedFence();
    IOLockUnlock(fRingLock);

    out->statusFlags = ringFlags;

    if (in->fenceSeq == 0ULL || completed >= in->fenceSeq) {
        out->completedSeq = completed;
        out->signaled     = 1u;
        out->elapsedUs    = 0u;
        return kIOReturnSuccess;
    }

    // Do not sleep on a sequence number that was never submitted or in dry-run mode
    if (in->fenceSeq > maxSubmitted || (ringFlags & kRingFlagHwDoorbell) == 0u) {
        out->completedSeq = completed;
        out->signaled     = 0u;
        out->elapsedUs    = 0u;
        return kIOReturnSuccess;
    }

    const uint32_t maxWaitMs =
        (in->timeoutMs > kMaxFenceWaitTimeoutMs) ? kMaxFenceWaitTimeoutMs : in->timeoutMs;
    uint32_t waitedMs = 0u;

    while (waitedMs < maxWaitMs) {
        IOSleep(1);
        ++waitedMs;

        IOLockLock(fRingLock);
        const bool stillReady = fGfxRing.isReady();
        completed = stillReady ? fGfxRing.readCompletedFence() : 0ULL;
        IOLockUnlock(fRingLock);

        if (!stillReady) return kIOReturnNotReady;
        if (completed >= in->fenceSeq) {
            out->completedSeq = completed;
            out->signaled     = 1u;
            out->elapsedUs    = waitedMs * 1000u;
            return kIOReturnSuccess;
        }
    }

    out->completedSeq = completed;
    out->signaled     = (completed >= in->fenceSeq) ? 1u : 0u;
    out->elapsedUs    = waitedMs * 1000u;
    return kIOReturnSuccess;
}

void AMDGPUBringup::publishTelemetry() {
    const auto *entry = lookupDevice(static_cast<uint16_t>(fInfo.deviceId));
    setProperty("GPUCodename", entry ? entry->name : "Unknown AMD GPU");
    setProperty("PCIDeviceID", static_cast<uint64_t>(fInfo.deviceId), 32);
    setProperty("PCIRevisionID", static_cast<uint64_t>(fInfo.revisionId), 32);
    setProperty("ActiveStage", static_cast<uint64_t>(fInfo.activeStage), 32);
    setProperty("VRAMSizeMB", static_cast<uint64_t>(fInfo.vramSizeMb), 32);
    setProperty("BAR0Phys", fInfo.bar0Phys, 64);
    setProperty("BAR0Size", fInfo.bar0Size, 64);
    setProperty("BAR2Phys", fBar2Phys, 64);
    setProperty("BAR2Size", fBar2Size, 64);
    setProperty("BAR5Phys", fInfo.bar5Phys, 64);
    setProperty("BAR5Size", fInfo.bar5Size, 64);
    setProperty("IPDiscoveryMagic", static_cast<uint64_t>(fInfo.ipDiscoveryMagic), 32);

    const char *methodStr = "none";
    if (fIpDiscovery.readMethod == kIpReadBar0Direct) methodStr = "bar0-direct";
    else if (fIpDiscovery.readMethod == kIpReadMmIndexIndirect) methodStr = "mm-index-indirect";

    setProperty("IPDiscoveryReadMethod", methodStr);
    setProperty("IPDiscoveryVersion", static_cast<uint64_t>(fIpDiscovery.tableVersion), 32);
    setProperty("IPDiscoveryNumDies", static_cast<uint64_t>(fIpDiscovery.numDies), 32);
    setProperty("IPDiscoveryBlockCount", static_cast<uint64_t>(fIpDiscovery.totalBlocks), 32);
    setProperty("IPDiscoveryChecksumOK", fIpDiscovery.binaryChecksumOk != 0);

    for (uint32_t i = 0; i < fIpDiscovery.totalBlocks; ++i) {
        const AMDGpuIpBlockOut &b = fIpDiscovery.blocks[i];
        if (b.hwId != 11 && b.hwId != 12 && b.hwId != 42 && b.hwId != 1 && b.hwId != 255 && b.hwId != 271) {
            continue;
        }
        char keyBuf[32];
        char valBuf[64];
        snprintf(keyBuf, sizeof(keyBuf), "IP_%s_%u_%u", amdgpuHwIdName(b.hwId), b.dieId, b.instanceNumber);
        snprintf(valBuf, sizeof(valBuf), "v%u.%u.%u base0=0x%llx",
                 b.major, b.minor, b.revision, static_cast<unsigned long long>(b.baseAddresses[0]));
        setProperty(keyBuf, valBuf);
    }

    if (fFwStatus.probeFlags & kFwFlagProbed) {
        setProperty("FwProbeFlags", static_cast<uint64_t>(fFwStatus.probeFlags), 32);
        setProperty("PSP_C2PMSG_33", static_cast<uint64_t>(fFwStatus.mp0C2pMsg33), 32);
        setProperty("PSP_C2PMSG_35", static_cast<uint64_t>(fFwStatus.mp0C2pMsg35), 32);
        setProperty("PSP_C2PMSG_81", static_cast<uint64_t>(fFwStatus.mp0C2pMsg81), 32);
        setProperty("PSP_BootloaderReady", (fFwStatus.probeFlags & kFwFlagPspBootloaderReady) != 0);
        setProperty("PSP_SosAlive", (fFwStatus.probeFlags & kFwFlagPspSosAlive) != 0);
        setProperty("SMU_C2PMSG_90", static_cast<uint64_t>(fFwStatus.mp1C2pMsg90), 32);
        setProperty("SMU_MP1_FW_FLAGS", static_cast<uint64_t>(fFwStatus.smnMp1FwFlags), 32);
        setProperty("SMU_InterruptsEnabled", (fFwStatus.probeFlags & kFwFlagSmuFwInterruptsEn) != 0);
        setProperty("SMU_ResponseReady", (fFwStatus.probeFlags & kFwFlagSmuResponseReady) != 0);
    }

    setProperty("AllocatorReady", fAllocatorReady);
    if (fAllocatorReady) {
        setProperty("VRAMArenaStart", fVramAlloc.base(), 64);
        setProperty("VRAMArenaSize", fVramAlloc.totalSize(), 64);
        setProperty("GARTApertureBase", fGartAlloc.base(), 64);
        setProperty("GARTApertureSize", fGartAlloc.totalSize(), 64);
        setProperty("GARTTablePhysAddr", fGartTablePhysAddr, 64);
        setProperty("GARTPteCount", static_cast<uint64_t>(fGartPteCount), 32);
    }

    setProperty("RingReady", (fRingFlags & kRingFlagReady) != 0u);
    if (fRingFlags & kRingFlagReady) {
        setProperty("RingMode", (fRingFlags & kRingFlagHwDoorbell) ? "hw-doorbell" : "dry-run");
        setProperty("RingGpuAddr", fGfxRing.ringGpuAddr(), 64);
        setProperty("RingPhysAddr", fGfxRingBuf.physAddr, 64);
        setProperty("RingWbGpuAddr", fGfxRing.wbGpuAddr(), 64);
        setProperty("RingDoorbellDwordOffset", static_cast<uint64_t>(fGfxRing.doorbellDwordOffset()), 32);
    }
}

void AMDGPUBringup::fillGpuInfo(AMDGpuInfoOut *out) const {
    if (out) *out = fInfo;
}

void AMDGPUBringup::fillIpBlocks(uint32_t startIndex, AMDGpuIpBlocksOut *out) const {
    if (!out) return;
    bzero(out, sizeof(*out));

    out->totalBlocks      = fIpDiscovery.totalBlocks;
    out->startIndex       = startIndex;
    out->tableVersion     = fIpDiscovery.tableVersion;
    out->numDies          = fIpDiscovery.numDies;
    out->readMethod       = fIpDiscovery.readMethod;
    out->binaryChecksumOk = fIpDiscovery.binaryChecksumOk;
    out->tableChecksumOk  = fIpDiscovery.tableChecksumOk;
    out->baseAddr64Bit    = fIpDiscovery.baseAddr64Bit;
    out->binarySize       = fIpDiscovery.binarySize;

    if (startIndex >= fIpDiscovery.totalBlocks) {
        return;
    }

    uint32_t remaining = fIpDiscovery.totalBlocks - startIndex;
    uint32_t count = (remaining > kMaxIpBlocksPerCall) ? kMaxIpBlocksPerCall : remaining;
    out->returnedBlocks = count;

    for (uint32_t i = 0; i < count; ++i) {
        out->blocks[i] = fIpDiscovery.blocks[startIndex + i];
    }
}

void AMDGPUBringup::fillFwStatus(AMDGpuFwStatusOut *out) const {
    if (out) *out = fFwStatus;
}

void AMDGPUBringup::fillMemStats(AMDGpuMemStatsOut *out) const {
    if (!out) return;
    bzero(out, sizeof(*out));
    if (!fBoLock) return;

    IOLockLock(fBoLock);
    out->allocatorReady    = fAllocatorReady ? 1u : 0u;
    out->activeBoCount     = fActiveBoCount;
    out->vramArenaStart    = fVramAlloc.base();
    out->vramArenaSize     = fVramAlloc.totalSize();
    out->vramUsedBytes     = fVramAlloc.usedBytes();
    out->gartApertureBase  = fGartAlloc.base();
    out->gartApertureSize  = fGartAlloc.totalSize();
    out->gartUsedBytes     = fGartAlloc.usedBytes();
    out->gartTablePhysAddr = fGartTablePhysAddr;
    out->gartPteCount      = fGartPteCount;
    out->activeGartPtes    = fActiveGartPtes;
    IOLockUnlock(fBoLock);
}

void AMDGPUBringup::fillRingStats(AMDGpuRingStatsOut *out) const {
    if (!out) return;
    bzero(out, sizeof(*out));
    if (!fRingLock) return;

    IOLockLock(fRingLock);
    out->ringReady           = (fRingFlags & kRingFlagReady) ? 1u : 0u;
    out->ringFlags           = fRingFlags;
    out->ringSizeDwords      = fGfxRing.sizeDwords();
    out->doorbellDwordOffset = fGfxRing.doorbellDwordOffset();
    out->ringGpuAddr         = fGfxRing.ringGpuAddr();
    out->ringPhysAddr        = fGfxRingBuf.physAddr;
    out->wbGpuAddr           = fGfxRing.wbGpuAddr();
    out->wbPhysAddr          = fGfxWbBuf.physAddr;
    out->wptrDwords          = fGfxRing.wptr();
    out->rptrDwords          = fGfxRing.readRptr();
    out->lastSubmittedFence  = fGfxRing.lastSubmittedFence();
    out->lastCompletedFence  = fGfxRing.readCompletedFence();
    IOLockUnlock(fRingLock);
}

void AMDGPUBringup::stop(IOService *provider) {
    teardownRing();
    teardownAllocator();
    if (fMmioMap) {
        fMmioMap->release();
        fMmioMap = nullptr;
        fMmioBase = nullptr;
    }
    super::stop(provider);
}

void AMDGPUBringup::free() {
    if (fRingLock) {
        IOLockFree(fRingLock);
        fRingLock = nullptr;
    }
    if (fBoLock) {
        IOLockFree(fBoLock);
        fBoLock = nullptr;
    }
    if (fSmnLock) {
        IOLockFree(fSmnLock);
        fSmnLock = nullptr;
    }
    super::free();
}

// ============================================================================
// IOUserClient: Userspace Transport Seam for Darwin Mesa RADV / amdgpu-probe
// ============================================================================

#undef super
#define super IOUserClient
OSDefineMetaClassAndStructors(AMDGPUBringupUserClient, IOUserClient)

bool AMDGPUBringupUserClient::initWithTask(task_t owningTask, void *securityToken,
                                           UInt32 type, OSDictionary *properties) {
    return super::initWithTask(owningTask, securityToken, type, properties);
}

bool AMDGPUBringupUserClient::start(IOService *provider) {
    if (!super::start(provider)) return false;
    fProvider = OSDynamicCast(AMDGPUBringup, provider);
    return fProvider != nullptr;
}

IOReturn AMDGPUBringupUserClient::clientClose() {
    if (fProvider) {
        fProvider->releaseClientBos(this);
    }
    terminate();
    return kIOReturnSuccess;
}

IOReturn AMDGPUBringupUserClient::clientMemoryForType(UInt32 type,
                                                      IOOptionBits *options,
                                                      IOMemoryDescriptor **memory) {
    if (!fProvider || !memory) return kIOReturnBadArgument;
    return fProvider->retainBoMemoryForClient(this, type, options, memory);
}

IOReturn AMDGPUBringupUserClient::sGetGpuInfo(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *self = static_cast<AMDGPUBringupUserClient *>(target);
    if (!self || !self->fProvider || !args->structureOutput ||
        args->structureOutputSize < sizeof(AMDGpuInfoOut)) {
        return kIOReturnBadArgument;
    }
    self->fProvider->fillGpuInfo(static_cast<AMDGpuInfoOut *>(args->structureOutput));
    args->structureOutputSize = sizeof(AMDGpuInfoOut);
    return kIOReturnSuccess;
}

IOReturn AMDGPUBringupUserClient::sAllocBo(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *self = static_cast<AMDGPUBringupUserClient *>(target);
    if (!self || !self->fProvider ||
        !args->structureInput || args->structureInputSize < sizeof(AMDGpuAllocBoIn) ||
        !args->structureOutput || args->structureOutputSize < sizeof(AMDGpuAllocBoOut)) {
        return kIOReturnBadArgument;
    }
    const auto *in = static_cast<const AMDGpuAllocBoIn *>(args->structureInput);
    auto *out      = static_cast<AMDGpuAllocBoOut *>(args->structureOutput);

    const IOReturn kr = self->fProvider->allocBoForClient(self, in, out);
    if (kr == kIOReturnSuccess) {
        args->structureOutputSize = sizeof(AMDGpuAllocBoOut);
    }
    return kr;
}

IOReturn AMDGPUBringupUserClient::sSubmitCs(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *self = static_cast<AMDGPUBringupUserClient *>(target);
    if (!self || !self->fProvider ||
        !args->structureInput || args->structureInputSize < sizeof(AMDGpuSubmitCsIn) ||
        !args->structureOutput || args->structureOutputSize < sizeof(AMDGpuSubmitCsOut)) {
        return kIOReturnBadArgument;
    }
    const auto *in = static_cast<const AMDGpuSubmitCsIn *>(args->structureInput);
    auto *out      = static_cast<AMDGpuSubmitCsOut *>(args->structureOutput);

    const IOReturn kr = self->fProvider->submitCsForClient(self, in, out);
    if (kr == kIOReturnSuccess) {
        args->structureOutputSize = sizeof(AMDGpuSubmitCsOut);
    }
    return kr;
}

IOReturn AMDGPUBringupUserClient::sGetIpBlocks(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *self = static_cast<AMDGPUBringupUserClient *>(target);
    if (!self || !self->fProvider ||
        !args->structureInput || args->structureInputSize < sizeof(AMDGpuIpBlocksIn) ||
        !args->structureOutput || args->structureOutputSize < sizeof(AMDGpuIpBlocksOut)) {
        return kIOReturnBadArgument;
    }

    const auto *in = static_cast<const AMDGpuIpBlocksIn *>(args->structureInput);
    auto *out      = static_cast<AMDGpuIpBlocksOut *>(args->structureOutput);

    self->fProvider->fillIpBlocks(in->startIndex, out);
    args->structureOutputSize = sizeof(AMDGpuIpBlocksOut);
    return kIOReturnSuccess;
}

IOReturn AMDGPUBringupUserClient::sGetFwStatus(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *self = static_cast<AMDGPUBringupUserClient *>(target);
    if (!self || !self->fProvider || !args->structureOutput ||
        args->structureOutputSize < sizeof(AMDGpuFwStatusOut)) {
        return kIOReturnBadArgument;
    }
    self->fProvider->fillFwStatus(static_cast<AMDGpuFwStatusOut *>(args->structureOutput));
    args->structureOutputSize = sizeof(AMDGpuFwStatusOut);
    return kIOReturnSuccess;
}

IOReturn AMDGPUBringupUserClient::sFreeBo(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *self = static_cast<AMDGPUBringupUserClient *>(target);
    if (!self || !self->fProvider ||
        !args->structureInput || args->structureInputSize < sizeof(AMDGpuFreeBoIn)) {
        return kIOReturnBadArgument;
    }
    const auto *in = static_cast<const AMDGpuFreeBoIn *>(args->structureInput);
    return self->fProvider->freeBoForClient(self, in->handle);
}

IOReturn AMDGPUBringupUserClient::sGetMemStats(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *self = static_cast<AMDGPUBringupUserClient *>(target);
    if (!self || !self->fProvider || !args->structureOutput ||
        args->structureOutputSize < sizeof(AMDGpuMemStatsOut)) {
        return kIOReturnBadArgument;
    }
    self->fProvider->fillMemStats(static_cast<AMDGpuMemStatsOut *>(args->structureOutput));
    args->structureOutputSize = sizeof(AMDGpuMemStatsOut);
    return kIOReturnSuccess;
}

IOReturn AMDGPUBringupUserClient::sWaitFence(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *self = static_cast<AMDGPUBringupUserClient *>(target);
    if (!self || !self->fProvider ||
        !args->structureInput || args->structureInputSize < sizeof(AMDGpuWaitFenceIn) ||
        !args->structureOutput || args->structureOutputSize < sizeof(AMDGpuWaitFenceOut)) {
        return kIOReturnBadArgument;
    }
    const auto *in = static_cast<const AMDGpuWaitFenceIn *>(args->structureInput);
    auto *out      = static_cast<AMDGpuWaitFenceOut *>(args->structureOutput);

    const IOReturn kr = self->fProvider->waitFenceForClient(in, out);
    if (kr == kIOReturnSuccess) {
        args->structureOutputSize = sizeof(AMDGpuWaitFenceOut);
    }
    return kr;
}

IOReturn AMDGPUBringupUserClient::sGetRingStats(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *self = static_cast<AMDGPUBringupUserClient *>(target);
    if (!self || !self->fProvider || !args->structureOutput ||
        args->structureOutputSize < sizeof(AMDGpuRingStatsOut)) {
        return kIOReturnBadArgument;
    }
    self->fProvider->fillRingStats(static_cast<AMDGpuRingStatsOut *>(args->structureOutput));
    args->structureOutputSize = sizeof(AMDGpuRingStatsOut);
    return kIOReturnSuccess;
}

IOReturn AMDGPUBringupUserClient::externalMethod(uint32_t selector,
                                                 IOExternalMethodArguments *arguments,
                                                 IOExternalMethodDispatch *dispatch,
                                                 OSObject *target,
                                                 void *reference) {
    (void)dispatch;
    (void)target;

    static const IOExternalMethodDispatch kDispatchTable[kSelectorCount] = {
        { sGetGpuInfo,   0, 0,                          0, sizeof(AMDGpuInfoOut)      },
        { sAllocBo,      0, sizeof(AMDGpuAllocBoIn),    0, sizeof(AMDGpuAllocBoOut)   },
        { sSubmitCs,     0, sizeof(AMDGpuSubmitCsIn),   0, sizeof(AMDGpuSubmitCsOut)  },
        { sGetIpBlocks,  0, sizeof(AMDGpuIpBlocksIn),   0, sizeof(AMDGpuIpBlocksOut)  },
        { sGetFwStatus,  0, 0,                          0, sizeof(AMDGpuFwStatusOut)  },
        { sFreeBo,       0, sizeof(AMDGpuFreeBoIn),     0, 0                          },
        { sGetMemStats,  0, 0,                          0, sizeof(AMDGpuMemStatsOut)  },
        { sWaitFence,    0, sizeof(AMDGpuWaitFenceIn),  0, sizeof(AMDGpuWaitFenceOut) },
        { sGetRingStats, 0, 0,                          0, sizeof(AMDGpuRingStatsOut) },
    };

    if (selector >= kSelectorCount) return kIOReturnBadArgument;
    return super::externalMethod(selector, arguments,
                                 const_cast<IOExternalMethodDispatch *>(&kDispatchTable[selector]),
                                 this, reference);
}