// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDMACGPU_FB_HPP
#define AMDMACGPU_FB_HPP

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/graphics/IOFramebuffer.h>
#include "AMDGPUDcnAux.hpp"
#include "AMDGPUDcnFlip.hpp"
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

    // Framebuffer geometry, timings, connection, and DDC/EDID overrides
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

    // Milestone 4C: opt-in HUBP0 primary surface page-flip & OTG0 timing staging API
    IOReturn        stageCrtcTimingForMode(const AMDGpuDisplayMode *mode,
                                           bool forceDryRun,
                                           AMDGpuDcnFlipStatus *statusOut);
    IOReturn        flipPrimarySurface(uint64_t surfaceGpuAddr,
                                       uint32_t rowBytes,
                                       bool immediate,
                                       AMDGpuFlipResult *resultOut);

private:
    IOService          *fBringupProvider = nullptr;
    IODeviceMemory     *fFbAperture      = nullptr;
    IODeviceMemory     *fVramRange       = nullptr;
    IOMemoryDescriptor *fBar5Desc        = nullptr;
    IOMemoryMap        *fBar5Map         = nullptr;
    volatile uint32_t  *fMmioBase        = nullptr;
    IOLock             *fFlipLock        = nullptr;
    bool                fBar5Writable    = false;

    // Provider properties read from AMDGPUBringup
    uint32_t fDeviceId    = 0u;
    uint32_t fVramSizeMB  = 0u;
    uint64_t fBar0Phys    = 0ULL;
    uint64_t fBar0Size    = 0ULL;
    uint64_t fBar5Phys    = 0ULL;
    uint64_t fBar5Size    = 0ULL;

    // Active inherited GOP / display mode state
    uint64_t        fFbPhysBase     = 0ULL;
    uint64_t        fFbByteSize     = 0ULL;
    uint32_t        fGopWidth       = 1024u;
    uint32_t        fGopHeight      = 768u;
    uint32_t        fGopRowBytes    = 4096u;
    uint32_t        fDepthBits      = 32u;
    uint32_t        fRefreshHz      = 60u;
    IODisplayModeID fCurrentModeId  = kAMDMacGPUDefaultModeID;
    bool            fAllowSoftSet   = false;

    // Milestone 4A/4B DCN, AUX EDID, and multi-mode state
    AMDGpuDmuInfo        fDmuInfo {};
    AMDGpuDcnTimingState fDcnState {};
    uint8_t              fEdidRaw[kMaxEdidBytes] {};
    size_t               fEdidLen         = 0u;
    bool                 fEdidValid       = false;
    int32_t              fAuxChannelUsed  = -1;
    AMDGpuEdidSummary    fEdidSummary {};
    AMDGpuModeTable      fModeTable {};

    // Milestone 4C: opt-in HUBP0 page-flip & OTG0 CRTC timing staging state
    bool                 fAllowHwFlip          = false;
    bool                 fAllowHwModeset       = false;
    bool                 fRunFlipSelfTest      = false;
    bool                 fHasOtgLockOverride   = false;
    bool                 fHasFlipCtrlOverride  = false;
    uint32_t             fOtgLockOffOverride   = 0u;
    uint32_t             fFlipCtrlOffOverride  = 0u;
    AMDGpuDcnFlipState   fFlipState {};

    static uint64_t readProviderUint(IOService *provider, const char *key);
    static uint32_t sDcnRead32(void *ctx, uint32_t dwordReg);
    static void     sDcnWrite32(void *ctx, uint32_t dwordReg, uint32_t value);
    static void     sDcnDelayUs(void *ctx, uint32_t microseconds);

    bool                     ensureBar5Mapped(bool needWrite);
    uint32_t                 readMmio32(uint32_t dwordReg) const;
    void                     writeMmio32(uint32_t dwordReg, uint32_t value) const;
    const AMDGpuDisplayMode *findMode(IODisplayModeID displayMode) const;
    bool                     resolveFlipRegs(AMDGpuDcnFlipRegs *out) const;
    bool                     tryLoadInjectedEdid();
    void                     probeDcnReadOnly();
    void                     probeEdid();
    void                     runOptionalFlipSelfTest();
    void                     publishFlipTelemetry(const AMDGpuDcnFlipState &snap);
    void                     publishFbTelemetry();
};

#endif // AMDMACGPU_FB_HPP