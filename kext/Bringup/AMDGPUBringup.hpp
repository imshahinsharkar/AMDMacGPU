// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_BRINGUP_HPP
#define AMDGPU_BRINGUP_HPP

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/pci/IOPCIDevice.h>
#include "AMDGPUAllocator.hpp"
#include "AMDGPUDeviceTable.hpp"
#include "AMDGPUIPDiscovery.hpp"
#include "AMDGPUPm4Ring.hpp"
#include "AMDGPUSmnStatus.hpp"
#include "AMDGPUUserClientAbi.hpp"

struct AMDGpuBoSlot {
    bool                      inUse;
    uint32_t                  handle;
    uint32_t                  domain;
    uint32_t                  boFlags;
    uint64_t                  alignedSize;
    uint64_t                  gpuAddr;
    uint64_t                  firstPhysAddr;
    uint32_t                  pageCount;
    uint32_t                  gartFirstPage;
    IOBufferMemoryDescriptor *sysMemDesc;
    void                     *ownerClient;
};

struct AMDGpuKernelGartBuf {
    IOBufferMemoryDescriptor *desc;
    void                     *cpuPtr;
    uint64_t                  gpuAddr;
    uint64_t                  physAddr;
    uint64_t                  alignedSize;
    uint32_t                  gartFirstPage;
    uint32_t                  pageCount;
};

class AMDGPUBringup : public IOService {
public:
    IOReturn newUserClient(task_t owningTask, void *securityID,
                           UInt32 type, IOUserClient **handler) override;
    OSDeclareDefaultStructors(AMDGPUBringup)

public:
    bool       init(OSDictionary *dict = nullptr) override;
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool       start(IOService *provider) override;
    void       stop(IOService *provider) override;
    void       free() override;

    void       fillGpuInfo(AMDGpuInfoOut *out) const;
    void       fillIpBlocks(uint32_t startIndex, AMDGpuIpBlocksOut *out) const;
    void       fillFwStatus(AMDGpuFwStatusOut *out) const;
    void       fillMemStats(AMDGpuMemStatsOut *out) const;
    void       fillRingStats(AMDGpuRingStatsOut *out) const;

    IOReturn   allocBoForClient(void *ownerClient, const AMDGpuAllocBoIn *in, AMDGpuAllocBoOut *out);
    IOReturn   freeBoForClient(void *ownerClient, uint32_t handle);
    void       releaseClientBos(void *ownerClient);
    IOReturn   retainBoMemoryForClient(void *ownerClient,
                                       uint32_t handle,
                                       IOOptionBits *options,
                                       IOMemoryDescriptor **memoryOut);

    IOReturn   submitCsForClient(void *ownerClient, const AMDGpuSubmitCsIn *in, AMDGpuSubmitCsOut *out);
    IOReturn   waitFenceForClient(const AMDGpuWaitFenceIn *in, AMDGpuWaitFenceOut *out);

private:
    IOPCIDevice *fPciDev          = nullptr;
    IOMemoryMap *fMmioMap         = nullptr;
    volatile uint32_t *fMmioBase  = nullptr;
    IOMemoryMap *fDoorbellMap     = nullptr;
    volatile uint32_t *fDoorbellBase = nullptr;
    IOLock      *fSmnLock         = nullptr;
    IOLock      *fBoLock          = nullptr;
    IOLock      *fRingLock        = nullptr;

    uint32_t fStage               = 0;
    AMDGpuInfoOut fInfo {};
    AMDGpuIpDiscoveryResult fIpDiscovery {};
    AMDGpuFwStatusOut fFwStatus {};
    uint64_t fBar2Phys = 0ULL;
    uint64_t fBar2Size = 0ULL;

    // Milestone 2: VRAM + GART BO allocator state
    bool                      fAllocatorReady    = false;
    uint32_t                  fNextBoHandle      = 1u;
    uint32_t                  fActiveBoCount     = 0u;
    uint32_t                  fGartPteCount      = 0u;
    uint32_t                  fActiveGartPtes    = 0u;
    uint64_t                  fGartTablePhysAddr = 0ULL;
    IOBufferMemoryDescriptor *fGartTableDesc     = nullptr;
    uint64_t                 *fGartTableCpu      = nullptr;
    AMDGpuRangeAllocator      fVramAlloc;
    AMDGpuRangeAllocator      fGartAlloc;
    AMDGpuBoSlot              fBoSlots[kMaxActiveBos] {};

    // Milestone 3: PM4 command ring & doorbell state
    uint32_t                  fRingFlags         = 0u;
    AMDGpuKernelGartBuf       fGfxRingBuf {};
    AMDGpuKernelGartBuf       fGfxWbBuf {};
    AMDGpuPm4Ring             fGfxRing;

    const AMDGpuDeviceEntry *lookupDevice(uint16_t devId) const;
    void     recordBarGeometry();
    uint32_t readSmn32(uint32_t smnByteAddr) const;
    bool     ringDoorbell64(uint32_t doorbellDwordOffset, uint64_t value) const;
    bool     readVramIndirect(uint64_t vramByteOffset, uint8_t *dst, size_t byteLen) const;
    bool     readIpDiscoveryBlob(uint64_t vramRelOffset, uint8_t *dst, size_t byteLen, uint8_t *methodOut);
    void     probeStage1Mmio();
    void     probeStage2IpDiscovery();
    void     probeStage3FwStatus();
    void     initStage4Allocator();
    bool     allocKernelGartBuf(uint64_t sizeBytes, AMDGpuKernelGartBuf *out);
    void     freeKernelGartBuf(AMDGpuKernelGartBuf *buf);
    void     initStage5Ring();
    void     teardownRing();
    void     releaseSlotLocked(AMDGpuBoSlot &slot);
    void     teardownAllocator();
    void     publishTelemetry();
    uint32_t readMmio32(uint32_t dwordReg) const;
    void     writeMmio32(uint32_t dwordReg, uint32_t value) const;
};

// IOUserClient bridge: userspace (Mesa RADV / amdgpu-probe) reaches the driver through this class.
class AMDGPUBringupUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AMDGPUBringupUserClient)

public:
    bool       initWithTask(task_t owningTask, void *securityToken, UInt32 type, OSDictionary *properties) override;
    bool       start(IOService *provider) override;
    IOReturn   clientClose() override;
    IOReturn   clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override;
    IOReturn   externalMethod(uint32_t selector, IOExternalMethodArguments *arguments,
                              IOExternalMethodDispatch *dispatch, OSObject *target, void *reference) override;

private:
    static IOReturn sGetGpuInfo(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn sAllocBo(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn sSubmitCs(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn sGetIpBlocks(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn sGetFwStatus(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn sFreeBo(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn sGetMemStats(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn sWaitFence(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn sGetRingStats(OSObject *target, void *, IOExternalMethodArguments *args);

    AMDGPUBringup *fProvider = nullptr;
};

#endif // AMDGPU_BRINGUP_HPP