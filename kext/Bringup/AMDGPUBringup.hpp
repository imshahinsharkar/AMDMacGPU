// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_BRINGUP_HPP
#define AMDGPU_BRINGUP_HPP

#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/pci/IOPCIDevice.h>
#include "AMDGPUDeviceTable.hpp"
#include "AMDGPUIPDiscovery.hpp"

class AMDGPUBringup : public IOService {
    OSDeclareDefaultStructors(AMDGPUBringup)

public:
    bool       init(OSDictionary *dict = nullptr) override;
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool       start(IOService *provider) override;
    void       stop(IOService *provider) override;
    void       free() override;

    void       fillGpuInfo(AMDGpuInfoOut *out) const;
    void       fillIpBlocks(uint32_t startIndex, AMDGpuIpBlocksOut *out) const;

private:
    IOPCIDevice *fPciDev          = nullptr;
    IOMemoryMap *fMmioMap         = nullptr;
    volatile uint32_t *fMmioBase  = nullptr;

    uint32_t fStage               = 0;
    AMDGpuInfoOut fInfo {};
    AMDGpuIpDiscoveryResult fIpDiscovery {};

    const AMDGpuDeviceEntry *lookupDevice(uint16_t devId) const;
    uint32_t readMmio32(uint32_t dwordReg) const;
    void     writeMmio32(uint32_t dwordReg, uint32_t value) const;
    bool     readVramIndirect(uint64_t vramByteOffset, uint8_t *dst, size_t byteLen) const;
    bool     readIpDiscoveryBlob(uint64_t vramRelOffset, uint8_t *dst, size_t byteLen, uint8_t *methodOut);

    void     recordBarGeometry();
    void     probeStage1Mmio();
    void     probeStage2IpDiscovery();
    void     publishTelemetry();
};

class AMDGPUBringupUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AMDGPUBringupUserClient)

public:
    bool     initWithTask(task_t owningTask, void *securityToken, UInt32 type, OSDictionary *properties) override;
    bool     start(IOService *provider) override;
    IOReturn clientClose() override;
    IOReturn externalMethod(uint32_t selector,
                            IOExternalMethodArguments *arguments,
                            IOExternalMethodDispatch *dispatch,
                            OSObject *target,
                            void *reference) override;

private:
    AMDGPUBringup *fProvider = nullptr;

    static IOReturn sGetGpuInfo(OSObject *target, void *ref, IOExternalMethodArguments *args);
    static IOReturn sAllocBoStub(OSObject *target, void *ref, IOExternalMethodArguments *args);
    static IOReturn sSubmitCsStub(OSObject *target, void *ref, IOExternalMethodArguments *args);
    static IOReturn sGetIpBlocks(OSObject *target, void *ref, IOExternalMethodArguments *args);
};

#endif // AMDGPU_BRINGUP_HPP