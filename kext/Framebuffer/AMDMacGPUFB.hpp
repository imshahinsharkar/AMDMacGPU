// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDMACGPU_FB_HPP
#define AMDMACGPU_FB_HPP

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/graphics/IOFramebuffer.h>
#include "AMDGPUDcnProbe.hpp"

static constexpr IODisplayModeID kAMDMacGPUDefaultModeID = 1;

class AMDMacGPUFB : public IOFramebuffer {
    OSDeclareDefaultStructors(AMDMacGPUFB)

public:
    bool       init(OSDictionary *dict = nullptr) override;
    IOService *probe(IOService *provider, SInt32 *score) override;
    IOReturn   enableController() override;
    void       stop(IOService *provider) override;
    void       free() override;

    // Required IOFramebuffer pure virtual overrides
    IODeviceMemory *getApertureRange(IOPixelAperture aperture) override;
    const char     *getPixelFormats() override;
    IOItemCount     getDisplayModeCount() override;
    IOReturn        getDisplayModes(IODisplayModeID *allDisplayModes) override;
    IOReturn        getInformationForDisplayMode(IODisplayModeID displayMode,
                                                 IODisplayModeInformation *info) override;
    UInt64          getPixelFormatsForDisplayMode(IODisplayModeID displayMode,
                                                  IOIndex depth) override;
    IOReturn        getPixelInformation(IODisplayModeID displayMode,
                                        IOIndex depth,
                                        IOPixelAperture aperture,
                                        IOPixelInformation *pixelInfo) override;
    IOReturn        getCurrentDisplayMode(IODisplayModeID *displayMode,
                                          IOIndex *depth) override;

    // Framebuffer geometry, timings, connection, and DDC overrides
    IODeviceMemory *getVRAMRange() override;
    IOItemCount     getConnectionCount() override;
    IOReturn        getStartupDisplayMode(IODisplayModeID *displayMode,
                                          IOIndex *depth) override;
    IOReturn        setDisplayMode(IODisplayModeID displayMode,
                                   IOIndex depth) override;
    IOReturn        setStartupDisplayMode(IODisplayModeID displayMode,
                                          IOIndex depth) override;
    IOReturn        getTimingInfoForDisplayMode(IODisplayModeID displayMode,
                                                IOTimingInformation *info) override;
    IOReturn        connectFlags(IOIndex connectIndex,
                                 IODisplayModeID displayMode,
                                 IOOptionBits *flags) override;
    IOReturn        getAttribute(IOSelect attribute, uintptr_t *value) override;
    IOReturn        getAttributeForConnection(IOIndex connectIndex,
                                              IOSelect attribute,
                                              uintptr_t *value) override;
    IOReturn        setAttributeForConnection(IOIndex connectIndex,
                                              IOSelect attribute,
                                              uintptr_t value) override;
    bool            hasDDCConnect(IOIndex connectIndex) override;
    IOReturn        getDDCBlock(IOIndex connectIndex,
                                UInt32 blockNumber,
                                IOSelect blockType,
                                IOOptionBits options,
                                UInt8 *data,
                                IOByteCount *length) override;

private:
    IOService          *fBringupProvider = nullptr;
    IODeviceMemory     *fFbAperture      = nullptr;
    IODeviceMemory     *fVramRange       = nullptr;
    IOMemoryDescriptor *fBar5Desc        = nullptr;
    IOMemoryMap        *fBar5Map         = nullptr;
    volatile uint32_t  *fMmioBase        = nullptr;

    // Provider properties read from AMDGPUBringup
    uint32_t fDeviceId    = 0u;
    uint32_t fVramSizeMB  = 0u;
    uint64_t fBar0Phys    = 0ULL;
    uint64_t fBar0Size    = 0ULL;
    uint64_t fBar5Phys    = 0ULL;
    uint64_t fBar5Size    = 0ULL;

    // Active inherited GOP / display mode state
    uint64_t fFbPhysBase  = 0ULL;
    uint64_t fFbByteSize  = 0ULL;
    uint32_t fWidth       = 1024u;
    uint32_t fHeight      = 768u;
    uint32_t fRowBytes    = 4096u;
    uint32_t fDepthBits   = 32u;
    uint32_t fRefreshHz   = 60u;

    AMDGpuDmuInfo        fDmuInfo {};
    AMDGpuDcnTimingState fDcnState {};

    static uint64_t readProviderUint(IOService *provider, const char *key);
    uint32_t        readMmio32(uint32_t dwordReg) const;
    void            probeDcnReadOnly();
    void            publishFbTelemetry();
};

#endif // AMDMACGPU_FB_HPP
