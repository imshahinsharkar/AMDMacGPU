// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_DEVICE_TABLE_HPP
#define AMDGPU_DEVICE_TABLE_HPP

#include <stddef.h>
#include <stdint.h>

static constexpr uint32_t IP_DISCOVERY_SIGNATURE       = 0x49504456u; // "IPDV"
static constexpr uint32_t kIpDiscoverySignature        = IP_DISCOVERY_SIGNATURE;
static constexpr uint32_t kIpDiscoveryTableSignature   = 0x42494454u; // "TDIB"
static constexpr uint32_t kAmddgpuMaxIpBlocks          = 64u;
static constexpr uint32_t kMaxStoredIpBlocks           = kAmddgpuMaxIpBlocks;
static constexpr uint32_t kMaxIpBaseAddresses          = 6u;

enum AMDGpuFamily : uint32_t {
    kAmddgpuFamilyUnknown = 0u,
    kAmddgpuFamilyVega    = 1u, // GFX9
    kAmddgpuFamilyNavi2   = 2u, // RDNA 2 / GFX10
    kAmddgpuFamilyNavi3   = 3u, // RDNA 3 / GFX11
    kAmddgpuFamilyNavi4   = 4u, // RDNA 4 / GFX12
};

struct AMDGpuDeviceEntry {
    uint16_t     vendorId;
    uint16_t     deviceId;
    AMDGpuFamily family;
    uint8_t      isApu;
    uint8_t      gcMajor;
    uint8_t      gcMinor;
    const char  *name;
};

static constexpr AMDGpuDeviceEntry kAmddgpuDeviceTable[] = {
    // Renoir APU (verified from ioreg: AMD Radeon RX Renoir Graphics, rev 0xC4, subsys 0x1EC2)
    { 0x1002u, 0x1636u, kAmddgpuFamilyVega,  1u, 9u,  0u, "Radeon RX Renoir Graphics" },
    // Navi 32 / RDNA 3 reference entry used in userspace mock bring-up
    { 0x1002u, 0x747Eu, kAmddgpuFamilyNavi3, 0u, 11u, 0u, "Radeon RX 7800 XT / 7700 XT (Navi 32)" },
};

// ABI-locked 72-byte status struct shared between AMDGPUBringupUserClient and userspace
struct AMDGpuInfoOut {
    uint32_t vendorId;
    uint32_t deviceId;
    uint32_t revisionId;
    uint32_t isApu;
    uint32_t activeStage;
    uint32_t family;
    uint32_t vramSizeMb;
    uint32_t ipDiscoveryMagic;
    uint64_t bar0Phys;
    uint64_t bar0Size;
    uint64_t bar5Phys;
    uint64_t bar5Size;
    uint32_t reserved;
    uint32_t pad;
};

static_assert(sizeof(AMDGpuInfoOut) == 72, "AMDGpuInfoOut ABI size mismatch");
static_assert(alignof(AMDGpuInfoOut) == 8, "AMDGpuInfoOut ABI alignment mismatch");

struct AMDGpuIpBlockOut {
    uint16_t dieId;
    uint16_t hwId;
    uint8_t  instanceNumber;
    uint8_t  major;
    uint8_t  minor;
    uint8_t  revision;
    uint8_t  harvest;
    uint8_t  subRevision;
    uint8_t  variant;
    uint8_t  numBaseAddress;
    uint16_t reserved;
    uint64_t baseAddresses[kMaxIpBaseAddresses];
};

static inline const AMDGpuDeviceEntry *amdgpuFindDeviceEntry(uint16_t vendorId, uint16_t deviceId) {
    const size_t count = sizeof(kAmddgpuDeviceTable) / sizeof(kAmddgpuDeviceTable[0]);
    for (size_t i = 0; i < count; ++i) {
        if (kAmddgpuDeviceTable[i].vendorId == vendorId &&
            kAmddgpuDeviceTable[i].deviceId == deviceId) {
            return &kAmddgpuDeviceTable[i];
        }
    }
    return nullptr;
}

#endif // AMDGPU_DEVICE_TABLE_HPP