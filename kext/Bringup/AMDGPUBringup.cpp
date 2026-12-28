// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include "AMDGPUBringup.hpp"
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>

#define super IOService
OSDefineMetaClassAndStructors(AMDGPUBringup, IOService)

bool AMDGPUBringup::init(OSDictionary *dict) {
    if (!super::init(dict)) return false;
    bzero(&fInfo, sizeof(fInfo));
    bzero(&fIpDiscovery, sizeof(fIpDiscovery));
    bzero(&fFwStatus, sizeof(fFwStatus));
    bzero(fBoSlots, sizeof(fBoSlots));
    fVramAlloc.reset();
    fGartAlloc.reset();

    fSmnLock = IOLockAlloc();
    fBoLock  = IOLockAlloc();
    if (!fSmnLock || !fBoLock) {
        if (fSmnLock) { IOLockFree(fSmnLock); fSmnLock = nullptr; }
        if (fBoLock)  { IOLockFree(fBoLock);  fBoLock  = nullptr; }
        return false;
    }
    return true;
}

const AMDGpuDeviceEntry *AMDGPUBringup::lookupDevice(uint16_t devId) const {
    const size_t count = sizeof(kKnownDevices) / sizeof(kKnownDevices[0]);
    for (size_t i = 0; i < count; ++i) {
        if (kKnownDevices[i].deviceId == devId) return &kKnownDevices[i];
    }
    return nullptr;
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

bool AMDGPUBringup::start(IOService *provider) {
    if (!super::start(provider)) return false;

    fPciDev = OSDynamicCast(IOPCIDevice, provider);
    if (!fPciDev) return false;

    PE_parse_boot_argn("amdgpu_stage", &fStage, sizeof(fStage));

    fInfo.vendorId    = fPciDev->configRead16(kIOPCIConfigVendorID);
    fInfo.deviceId    = fPciDev->configRead16(kIOPCIConfigDeviceID);
    fInfo.revisionId  = fPciDev->configRead8(kIOPCIConfigRevisionID);
    fInfo.activeStage = static_cast<uint16_t>(fStage);

    const auto *entry = lookupDevice(fInfo.deviceId);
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

    publishTelemetry();
    registerService();

    IOLog("AMDGPUBringup: dev=0x%04x rev=0x%02x stage=%u vram=%uMB ipBlocks=%u fwFlags=0x%08x allocReady=%u\n",
          fInfo.deviceId, fInfo.revisionId, fStage, fInfo.vramSizeMB,
          fIpDiscovery.totalBlocks, fFwStatus.probeFlags, fAllocatorReady ? 1u : 0u);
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
    inspectBar(kIOPCIConfigBaseAddress2, fInfo.bar2Phys, fInfo.bar2Size);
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
    if (byteOffset + 4 > fMmioMap->getLength()) return;
    fMmioBase[dwordReg] = value;
}

uint32_t AMDGPUBringup::readSmn32(uint32_t smnByteAddr) const {
    if (!fMmioBase || !fMmioMap || !fSmnLock) return 0xFFFFFFFFu;
    if (fFwStatus.pcieIndex2Reg == 0 || fFwStatus.pcieData2Reg == 0) return 0xFFFFFFFFu;

    const uint64_t idxByte  = static_cast<uint64_t>(fFwStatus.pcieIndex2Reg) * 4ULL;
    const uint64_t dataByte = static_cast<uint64_t>(fFwStatus.pcieData2Reg) * 4ULL;
    const uint64_t mmioLen  = fMmioMap->getLength();
    if (idxByte + 4 > mmioLen || dataByte + 4 > mmioLen) {
        return 0xFFFFFFFFu;
    }

    IOLockLock(fSmnLock);
    writeMmio32(fFwStatus.pcieIndex2Reg, smnByteAddr);
    const uint32_t val = readMmio32(fFwStatus.pcieData2Reg);
    IOLockUnlock(fSmnLock);
    return val;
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

    // Fallback for small-BAR / non-ReBAR systems (or forced via boot-arg)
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
        fInfo.vramSizeMB = memsizeMB;
    }
}

void AMDGPUBringup::probeStage2IpDiscovery() {
    if (fInfo.vramSizeMB == 0) {
        setProperty("Stage2Error", "VRAMSizeMB is 0; cannot locate top-of-VRAM IP Discovery TMR");
        return;
    }

    const uint64_t vramBytes = static_cast<uint64_t>(fInfo.vramSizeMB) * 1024ULL * 1024ULL;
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

    // 1. Read-only MP0 (PSP) MMIO status registers if IP Discovery supplied MP0 base
    if (fFwStatus.mp0Major != 0) {
        fFwStatus.mp0C2pMsg33 = readMmio32(fFwStatus.mp0BaseDword + kMp0C2pMsg33Offset);
        fFwStatus.mp0C2pMsg35 = readMmio32(fFwStatus.mp0BaseDword + kMp0C2pMsg35Offset);
        fFwStatus.mp0C2pMsg81 = readMmio32(fFwStatus.mp0BaseDword + kMp0C2pMsg81Offset);
    }

    // 2. Read-only MP1 (SMU) MMIO response registers if IP Discovery supplied MP1 base
    if (fFwStatus.mp1Major != 0) {
        fFwStatus.mp1C2pMsg82 = readMmio32(fFwStatus.mp1BaseDword + kMp1C2pMsg82Offset);
        fFwStatus.mp1C2pMsg90 = readMmio32(fFwStatus.mp1BaseDword + kMp1C2pMsg90Offset);
    }

    // 3. Read-only SMN probe via NBIF PCIE_INDEX2/PCIE_DATA2
    //    Skipped by default on APUs unless amdgpu_allow_apu_smn=1 is set.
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

    // 1. Carve safe VRAM arena between UEFI GOP framebuffer (bottom) and IP Discovery/PSP (top)
    const uint64_t totalVramBytes = static_cast<uint64_t>(fInfo.vramSizeMB) * 1024ULL * 1024ULL;
    uint64_t vramStart = 0ULL;
    uint64_t vramSize  = 0ULL;
    amdgpuComputeSafeVramArena(totalVramBytes, &vramStart, &vramSize);
    fVramAlloc.init(vramStart, vramSize);

    // 2. Place GART aperture safely above VRAM (at least 4 GiB)
    uint64_t gartBase = kGartDefaultApertureBase;
    if (totalVramBytes > gartBase) {
        gartBase = amdgpuAlignUp(totalVramBytes, 256ULL * 1024ULL * 1024ULL);
    }
    const uint64_t gartSize = kGartDefaultApertureSize;
    const uint32_t pteCount = static_cast<uint32_t>(gartSize / kGpuPageSize);
    const size_t   pteBytes = static_cast<size_t>(pteCount) * sizeof(uint64_t); // 256 KiB

    // Allocate physically contiguous shadow GART PTE table (staged for Milestone 3 VM_CONTEXT0)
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

    // Find an empty BO table slot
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

        // Populate AMD 64-bit shadow GART PTEs for every 4 KiB scatter-gather page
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
        // VRAM domain BO (carved safely inside [vramArenaStart, vramArenaStart + vramArenaSize))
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
            *memoryOut = vramDesc; // already retained (+1) for IOUserClient caller
            return kIOReturnSuccess;
        }

        IOLockUnlock(fBoLock);
        return kIOReturnUnsupported;
    }

    IOLockUnlock(fBoLock);
    return kIOReturnNotFound;
}

void AMDGPUBringup::publishTelemetry() {
    const auto *entry = lookupDevice(fInfo.deviceId);
    setProperty("GPUCodename", entry ? entry->codename : "Unknown AMD GPU");
    setProperty("PCIDeviceID", static_cast<uint64_t>(fInfo.deviceId), 32);
    setProperty("PCIRevisionID", static_cast<uint64_t>(fInfo.revisionId), 32);
    setProperty("ActiveStage", static_cast<uint64_t>(fInfo.activeStage), 32);
    setProperty("VRAMSizeMB", static_cast<uint64_t>(fInfo.vramSizeMB), 32);
    setProperty("BAR0Phys", fInfo.bar0Phys, 64);
    setProperty("BAR0Size", fInfo.bar0Size, 64);
    setProperty("BAR2Phys", fInfo.bar2Phys, 64);
    setProperty("BAR2Size", fInfo.bar2Size, 64);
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

    // Publish key bring-up IP blocks to IORegistry for quick SSH / ioreg triage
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

    // Publish Stage 3 PSP/SMU firmware telemetry when probed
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

    // Publish Stage 4 allocator telemetry when initialized
    setProperty("AllocatorReady", fAllocatorReady);
    if (fAllocatorReady) {
        setProperty("VRAMArenaStart", fVramAlloc.base(), 64);
        setProperty("VRAMArenaSize", fVramAlloc.totalSize(), 64);
        setProperty("GARTApertureBase", fGartAlloc.base(), 64);
        setProperty("GARTApertureSize", fGartAlloc.totalSize(), 64);
        setProperty("GARTTablePhysAddr", fGartTablePhysAddr, 64);
        setProperty("GARTPteCount", static_cast<uint64_t>(fGartPteCount), 32);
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

void AMDGPUBringup::stop(IOService *provider) {
    teardownAllocator();
    if (fMmioMap) {
        fMmioMap->release();
        fMmioMap = nullptr;
        fMmioBase = nullptr;
    }
    super::stop(provider);
}

void AMDGPUBringup::free() {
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

IOReturn AMDGPUBringupUserClient::sSubmitCsStub(OSObject *, void *, IOExternalMethodArguments *) {
    return kIOReturnUnsupported; // Milestone 3: GFX/SDMA PM4 ring submission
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

IOReturn AMDGPUBringupUserClient::externalMethod(uint32_t selector,
                                                 IOExternalMethodArguments *arguments,
                                                 IOExternalMethodDispatch *dispatch,
                                                 OSObject *target,
                                                 void *reference) {
    (void)dispatch;
    (void)target;

    static const IOExternalMethodDispatch kDispatchTable[kSelectorCount] = {
        { sGetGpuInfo,   0, 0,                          0, sizeof(AMDGpuInfoOut)     },
        { sAllocBo,      0, sizeof(AMDGpuAllocBoIn),    0, sizeof(AMDGpuAllocBoOut)  },
        { sSubmitCsStub, 0, kIOUCVariableStructureSize, 0, kIOUCVariableStructureSize },
        { sGetIpBlocks,  0, sizeof(AMDGpuIpBlocksIn),   0, sizeof(AMDGpuIpBlocksOut) },
        { sGetFwStatus,  0, 0,                          0, sizeof(AMDGpuFwStatusOut) },
        { sFreeBo,       0, sizeof(AMDGpuFreeBoIn),     0, 0                         },
        { sGetMemStats,  0, 0,                          0, sizeof(AMDGpuMemStatsOut) },
    };

    if (selector >= kSelectorCount) return kIOReturnBadArgument;
    return super::externalMethod(selector, arguments,
                                 const_cast<IOExternalMethodDispatch *>(&kDispatchTable[selector]),
                                 this, reference);
}