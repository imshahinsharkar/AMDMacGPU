// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include "AMDMacGPUFB.hpp"
#include <IOKit/IOLib.h>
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
    return true;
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

uint32_t AMDMacGPUFB::readMmio32(uint32_t dwordReg) const {
    if (!fMmioBase || !fBar5Map) return 0xFFFFFFFFu;
    const uint64_t byteOff = static_cast<uint64_t>(dwordReg) * 4ULL;
    if (byteOff + 4ULL > fBar5Map->getLength()) return 0xFFFFFFFFu;
    return fMmioBase[dwordReg];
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

    if (fBar5Phys == 0ULL || fBar5Size < 0x10000ULL) {
        setProperty("DCNProbeStatus", "invalid BAR5 geometry from provider");
        return;
    }

    fBar5Desc = IOMemoryDescriptor::withPhysicalAddress(
        static_cast<IOPhysicalAddress>(fBar5Phys),
        static_cast<IOByteCount>(fBar5Size),
        kIODirectionIn);
    if (!fBar5Desc) {
        setProperty("DCNProbeStatus", "failed to create BAR5 IOMemoryDescriptor");
        return;
    }

    fBar5Map = fBar5Desc->map();
    if (!fBar5Map) {
        fBar5Desc->release();
        fBar5Desc = nullptr;
        setProperty("DCNProbeStatus", "failed to map BAR5 MMIO read-only");
        return;
    }

    fMmioBase = reinterpret_cast<volatile uint32_t *>(fBar5Map->getVirtualAddress());
    const uint32_t base = fDmuInfo.baseDword;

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

void AMDMacGPUFB::publishFbTelemetry() {
    setProperty("FBProviderDeviceID", static_cast<uint64_t>(fDeviceId), 32);
    setProperty("FBWidth", static_cast<uint64_t>(fWidth), 32);
    setProperty("FBHeight", static_cast<uint64_t>(fHeight), 32);
    setProperty("FBRowBytes", static_cast<uint64_t>(fRowBytes), 32);
    setProperty("FBDepthBits", static_cast<uint64_t>(fDepthBits), 32);
    setProperty("FBPhysBase", fFbPhysBase, 64);
    setProperty("FBByteSize", fFbByteSize, 64);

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
}

IOReturn AMDMacGPUFB::enableController() {
    fBringupProvider = getProvider();
    if (!fBringupProvider) {
        return kIOReturnNoDevice;
    }

    // 1. Read hardware geometry published by AMDGPUBringup (no link-time symbol coupling)
    fDeviceId   = static_cast<uint32_t>(readProviderUint(fBringupProvider, "PCIDeviceID"));
    fVramSizeMB = static_cast<uint32_t>(readProviderUint(fBringupProvider, "VRAMSizeMB"));
    fBar0Phys   = readProviderUint(fBringupProvider, "BAR0Phys");
    fBar0Size   = readProviderUint(fBringupProvider, "BAR0Size");
    fBar5Phys   = readProviderUint(fBringupProvider, "BAR5Phys");
    fBar5Size   = readProviderUint(fBringupProvider, "BAR5Size");

    if (OSString *dmuProp = OSDynamicCast(OSString, fBringupProvider->getProperty("IP_DMU_0_0"))) {
        amdgpuParseDmuPropString(dmuProp->getCStringNoCopy(), &fDmuInfo);
    }

    // 2. Inherit active UEFI GOP linear framebuffer geometry via IOPlatformExpert
    PE_Video bootVideo {};
    if (getPlatform() && getPlatform()->getConsoleInfo(&bootVideo) == kIOReturnSuccess &&
        bootVideo.v_baseAddr != 0 && bootVideo.v_width > 0 && bootVideo.v_height > 0) {
        fFbPhysBase = static_cast<uint64_t>(bootVideo.v_baseAddr);
        fWidth      = static_cast<uint32_t>(bootVideo.v_width);
        fHeight     = static_cast<uint32_t>(bootVideo.v_height);
        fRowBytes   = static_cast<uint32_t>(bootVideo.v_rowBytes);
        fDepthBits  = (bootVideo.v_depth > 0) ? static_cast<uint32_t>(bootVideo.v_depth) : 32u;
        fFbByteSize = static_cast<uint64_t>(fRowBytes) * static_cast<uint64_t>(fHeight);
    } else if (fBar0Phys != 0ULL && fBar0Size >= 16ULL * 1024ULL * 1024ULL) {
        fFbPhysBase = fBar0Phys;
        fWidth      = 1024u;
        fHeight     = 768u;
        fRowBytes   = fWidth * 4u;
        fDepthBits  = 32u;
        fFbByteSize = static_cast<uint64_t>(fRowBytes) * static_cast<uint64_t>(fHeight);
    } else {
        setProperty("FBInitError", "Neither UEFI GOP console nor BAR0 aperture is available");
        return kIOReturnNotReady;
    }

    // Page-align framebuffer aperture size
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

    // 3. Opt-in read-only DCN OTG0/HUBP0 display probe
    probeDcnReadOnly();
    publishFbTelemetry();

    IOLog("AMDMacGPUFB: enabled dev=0x%04x %ux%u@%uHz pitch=%u fbPhys=0x%llx dcnValid=%u\n",
          fDeviceId, fWidth, fHeight, fRefreshHz, fRowBytes,
          static_cast<unsigned long long>(fFbPhysBase),
          fDcnState.timingValid ? 1u : 0u);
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
    // Double-NUL terminated list of supported pixel encodings
    return IO32BitDirectPixels "\0";
}

IOItemCount AMDMacGPUFB::getDisplayModeCount() {
    return 1;
}

IOReturn AMDMacGPUFB::getDisplayModes(IODisplayModeID *allDisplayModes) {
    if (!allDisplayModes) return kIOReturnBadArgument;
    allDisplayModes[0] = kAMDMacGPUDefaultModeID;
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::getInformationForDisplayMode(IODisplayModeID displayMode,
                                                   IODisplayModeInformation *info) {
    if (!info || displayMode != kAMDMacGPUDefaultModeID) {
        return kIOReturnBadArgument;
    }
    bzero(info, sizeof(*info));
    info->nominalWidth  = fWidth;
    info->nominalHeight = fHeight;
    info->refreshRate   = static_cast<IOFixed1616>(fRefreshHz << 16);
    info->maxDepthIndex = 0;
    info->flags         = kDisplayModeValidFlag | kDisplayModeSafeFlag | kDisplayModeDefaultFlag;
    return kIOReturnSuccess;
}

UInt64 AMDMacGPUFB::getPixelFormatsForDisplayMode(IODisplayModeID displayMode, IOIndex depth) {
    (void)displayMode;
    (void)depth;
    return 0ULL; // Obsolete per Apple IOFramebuffer contract
}

IOReturn AMDMacGPUFB::getPixelInformation(IODisplayModeID displayMode,
                                          IOIndex depth,
                                          IOPixelAperture aperture,
                                          IOPixelInformation *pixelInfo) {
    if (!pixelInfo || displayMode != kAMDMacGPUDefaultModeID ||
        depth != 0 || aperture != kIOFBSystemAperture) {
        return kIOReturnBadArgument;
    }

    bzero(pixelInfo, sizeof(*pixelInfo));
    pixelInfo->bytesPerRow      = fRowBytes;
    pixelInfo->bytesPerPlane    = 0;
    pixelInfo->bitsPerPixel     = 32;
    pixelInfo->pixelType        = kIORGBDirectPixels;
    pixelInfo->componentCount   = 3;
    pixelInfo->bitsPerComponent = 8;
    pixelInfo->componentMasks[0] = 0x00FF0000u; // Red
    pixelInfo->componentMasks[1] = 0x0000FF00u; // Green
    pixelInfo->componentMasks[2] = 0x000000FFu; // Blue
    strncpy(pixelInfo->pixelFormat, IO32BitDirectPixels, sizeof(pixelInfo->pixelFormat) - 1);
    pixelInfo->flags        = 0;
    pixelInfo->activeWidth  = fWidth;
    pixelInfo->activeHeight = fHeight;
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::getCurrentDisplayMode(IODisplayModeID *displayMode, IOIndex *depth) {
    if (displayMode) *displayMode = kAMDMacGPUDefaultModeID;
    if (depth) *depth = 0;
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::getStartupDisplayMode(IODisplayModeID *displayMode, IOIndex *depth) {
    return getCurrentDisplayMode(displayMode, depth);
}

IOReturn AMDMacGPUFB::setDisplayMode(IODisplayModeID displayMode, IOIndex depth) {
    if (displayMode != kAMDMacGPUDefaultModeID || depth != 0) {
        return kIOReturnUnsupportedMode;
    }
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::setStartupDisplayMode(IODisplayModeID displayMode, IOIndex depth) {
    return setDisplayMode(displayMode, depth);
}

IOReturn AMDMacGPUFB::getTimingInfoForDisplayMode(IODisplayModeID displayMode,
                                                  IOTimingInformation *info) {
    if (!info || displayMode != kAMDMacGPUDefaultModeID) {
        return kIOReturnBadArgument;
    }
    bzero(info, sizeof(*info));
    info->appleTimingID = kIOTimingIDInvalid;

    if (fDcnState.timingValid &&
        fDcnState.activeWidth == fWidth &&
        fDcnState.activeHeight == fHeight) {
        const uint32_t hBlank = fDcnState.hTotal - fDcnState.activeWidth;
        const uint32_t vBlank = fDcnState.vTotal - fDcnState.activeHeight;
        const uint64_t pClk   = static_cast<uint64_t>(fDcnState.hTotal) *
                                static_cast<uint64_t>(fDcnState.vTotal) *
                                static_cast<uint64_t>(fRefreshHz);

        info->flags = kIODetailedTimingValid;
        info->detailedInfo.v2.horizontalActive       = fDcnState.activeWidth;
        info->detailedInfo.v2.horizontalBlanking     = hBlank;
        info->detailedInfo.v2.verticalActive         = fDcnState.activeHeight;
        info->detailedInfo.v2.verticalBlanking       = vBlank;
        info->detailedInfo.v2.horizontalSyncPulseWidth = fDcnState.hSyncWidth;
        info->detailedInfo.v2.verticalSyncPulseWidth   = fDcnState.vSyncWidth;
        info->detailedInfo.v2.pixelClock             = pClk;
        info->detailedInfo.v2.minPixelClock          = pClk;
        info->detailedInfo.v2.maxPixelClock          = pClk;
    }

    return kIOReturnSuccess;
}

IOItemCount AMDMacGPUFB::getConnectionCount() {
    return 1;
}

IOReturn AMDMacGPUFB::connectFlags(IOIndex connectIndex,
                                   IODisplayModeID displayMode,
                                   IOOptionBits *flags) {
    if (connectIndex != 0 || displayMode != kAMDMacGPUDefaultModeID || !flags) {
        return kIOReturnBadArgument;
    }
    *flags = kDisplayModeValidFlag | kDisplayModeSafeFlag | kDisplayModeDefaultFlag;
    return kIOReturnSuccess;
}

IOReturn AMDMacGPUFB::getAttribute(IOSelect attribute, uintptr_t *value) {
    if (!value) return kIOReturnBadArgument;
    switch (attribute) {
        case kIOHardwareCursorAttribute:
            *value = 0; // Use software cursor until DCN HUBP cursor plane is wired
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
            return kIOReturnUnsupported; // Milestone 4B: DCN AUX/I2C EDID read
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
    (void)connectIndex;
    return false; // Milestone 4B: DCN I2C/AUX DDC channel
}

IOReturn AMDMacGPUFB::getDDCBlock(IOIndex connectIndex,
                                  UInt32 blockNumber,
                                  IOSelect blockType,
                                  IOOptionBits options,
                                  UInt8 *data,
                                  IOByteCount *length) {
    (void)connectIndex;
    (void)blockNumber;
    (void)blockType;
    (void)options;
    (void)data;
    (void)length;
    return kIOReturnUnsupported;
}

void AMDMacGPUFB::stop(IOService *provider) {
    if (fBar5Map) {
        fBar5Map->release();
        fBar5Map  = nullptr;
        fMmioBase = nullptr;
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
    super::free();
}
