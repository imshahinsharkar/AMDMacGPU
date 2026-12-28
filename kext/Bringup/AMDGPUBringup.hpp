// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_BRINGUP_HPP
#define AMDGPU_BRINGUP_HPP

#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/pci/IOPCIDevice.h>
#include "AMDGPUDeviceTable.hpp"

class AMDGPUBringup : public IOService {
    OSDeclareDefaultStructors(AMDGPUBringup)

public:
    bool       init(OSDictionary *dict = nullptr) override;
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool       start(IOService *provider) override;
    void       stop(IOService *provider) override;
    void       free() override;

    void       fillGpuInfo(AMDGpuInfoOut *out) const;

private:
    IOPCIDevice *fPciDev    = nullptr;
    IOMemoryMap *fMmioMap   = nullptr;
    volatile uint32_t *fMmioBase = nullptr;

    uint32_t fStage = 0;
    AMDGpuInfoOut fInfo {};

    const AMDGpuDeviceEntry *lookupDevice(uint16_t devId) const;
    uint32_t readMmio32(uint32_t dwordReg) const;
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
};

#endif // AMDGPU_BRINGUP_HPP
