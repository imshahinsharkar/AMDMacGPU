// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include "AMDGPUBringup.hpp"
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <pexpert/pexpert.h>

#define super IOService
OSDefineMetaClassAndStructors(AMDGPUBringup, IOService)

bool AMDGPUBringup::init(OSDictionary *dict) {
    if (!super::init(dict)) return false;
    bzero(&fInfo, sizeof(fInfo));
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

    // Stage 0 (default): 100% read-only PCI & BAR geometry inspection
    recordBarGeometry();

    // Stage 1 (opt-in: amdgpu_stage=1): map BAR5 MMIO and read non-gated VRAM size reg
    if (fStage >= 1) {
        probeStage1Mmio();
    }

    // Stage 2 (opt-in: amdgpu_stage=2): read top 64 KiB of VRAM for IP Discovery magic
    if (fStage >= 2) {
        probeStage2IpDiscovery();
    }

    publishTelemetry();
    registerService();

    IOLog("AMDGPUBringup: started dev=0x%04x rev=0x%02x stage=%u vram=%uMB ipMagic=0x%08x\n",
          fInfo.deviceId, fInfo.revisionId, fStage, fInfo.vramSizeMB, fInfo.ipDiscoveryMagic);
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
    if (fInfo.vramSizeMB == 0 || fInfo.bar0Phys == 0 || fInfo.bar0Size < kIpDiscoveryTmrOffset) {
        setProperty("Stage2Error", "VRAM size or BAR0 aperture insufficient for direct TMR probe");
        return;
    }

    const uint64_t vramBytes = static_cast<uint64_t>(fInfo.vramSizeMB) * 1024ULL * 1024ULL;
    const uint64_t relOffset = vramBytes - kIpDiscoveryTmrOffset;

    // Only map directly if BAR0 covers the top of VRAM (e.g., ReBAR or UMA carveout)
    if (relOffset + kIpDiscoveryTmrOffset > fInfo.bar0Size) {
        setProperty("Stage2Error", "BAR0 smaller than VRAM; implement MM_INDEX/MM_DATA fallback");
        return;
    }

    IOMemoryDescriptor *desc = IOMemoryDescriptor::withPhysicalAddress(
        static_cast<IOPhysicalAddress>(fInfo.bar0Phys + relOffset),
        static_cast<IOByteCount>(kIpDiscoveryTmrOffset),
        kIODirectionIn);
    if (!desc) return;

    IOMemoryMap *map = desc->map();
    if (map) {
        const auto *hdr = reinterpret_cast<const volatile uint32_t *>(map->getVirtualAddress());
        fInfo.ipDiscoveryMagic = hdr[0];
        setProperty("IPDiscoveryMatched", fInfo.ipDiscoveryMagic == kIpDiscoverySignature);
        map->release();
    }
    desc->release();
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
}

void AMDGPUBringup::fillGpuInfo(AMDGpuInfoOut *out) const {
    if (out) *out = fInfo;
}

void AMDGPUBringup::stop(IOService *provider) {
    if (fMmioMap) {
        fMmioMap->release();
        fMmioMap = nullptr;
        fMmioBase = nullptr;
    }
    super::stop(provider);
}

void AMDGPUBringup::free() {
    super::free();
}

// ============================================================================
// IOUserClient: Userspace Transport Seam for Darwin Mesa RADV / metal2vulkan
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
    terminate();
    return kIOReturnSuccess;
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

IOReturn AMDGPUBringupUserClient::sAllocBoStub(OSObject *, void *, IOExternalMethodArguments *) {
    return kIOReturnUnsupported; // Milestone 2: GART / VRAM BO allocator
}

IOReturn AMDGPUBringupUserClient::sSubmitCsStub(OSObject *, void *, IOExternalMethodArguments *) {
    return kIOReturnUnsupported; // Milestone 3: GFX/SDMA PM4 ring submission
}

IOReturn AMDGPUBringupUserClient::externalMethod(uint32_t selector,
                                                 IOExternalMethodArguments *arguments,
                                                 IOExternalMethodDispatch *dispatch,
                                                 OSObject *target,
                                                 void *reference) {
    static const IOExternalMethodDispatch kDispatchTable[kSelectorCount] = {
        { sGetGpuInfo,   0, 0, 0, sizeof(AMDGpuInfoOut) },
        { sAllocBoStub,  0, kIOUCVariableStructureSize, 0, kIOUCVariableStructureSize },
        { sSubmitCsStub, 0, kIOUCVariableStructureSize, 0, kIOUCVariableStructureSize },
    };

    if (selector >= kSelectorCount) return kIOReturnBadArgument;
    return super::externalMethod(selector, arguments,
                                 const_cast<IOExternalMethodDispatch *>(&kDispatchTable[selector]),
                                 this, reference);
}
