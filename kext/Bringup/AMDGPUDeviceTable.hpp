// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_DEVICE_TABLE_HPP
#define AMDGPU_DEVICE_TABLE_HPP

#include <stdint.h>

static constexpr uint16_t kAMDVendorID = 0x1002;

// Linux amdgpu verified MMIO dword index (byte offset = 0x0de3 * 4 = 0x378c)
static constexpr uint32_t kMmRccConfigMemsize     = 0x0DE3;
static constexpr uint32_t kIpDiscoverySignature   = 0x28211407; // BINARY_SIGNATURE
static constexpr uint64_t kIpDiscoveryTmrOffset   = 64ULL * 1024ULL;

enum AMDGpuFamily : uint32_t {
    kFamilyUnknown = 0,
    kFamilyGfx9Apu = 1, // Vega APUs (Raven / Renoir / Cezanne / Barcelo)
    kFamilyRdna2   = 2, // Navi 2x & Rembrandt 660M/680M
    kFamilyRdna3   = 3, // Navi 3x & Phoenix/Hawk Point 780M
    kFamilyRdna4   = 4, // Navi 4x (RX 9060 / 9070 series)
};

struct AMDGpuDeviceEntry {
    uint16_t     deviceId;
    AMDGpuFamily family;
    const char  *codename;
    bool         isApu;
};

static constexpr AMDGpuDeviceEntry kKnownDevices[] = {
    { 0x15E7, kFamilyGfx9Apu, "Barcelo / Vega iGPU",    true  },
    { 0x1638, kFamilyGfx9Apu, "Cezanne / Vega iGPU",    true  },
    { 0x1636, kFamilyGfx9Apu, "Renoir / Vega iGPU",     true  },
    { 0x1681, kFamilyRdna2,   "Rembrandt / Radeon 680M",true  },
    { 0x164D, kFamilyRdna2,   "Rembrandt-R / 680M",     true  },
    { 0x15BF, kFamilyRdna3,   "Phoenix / Radeon 780M",  true  },
    { 0x747E, kFamilyRdna3,   "Navi 32 / RX 7800 XT",   false },
    { 0x744C, kFamilyRdna3,   "Navi 31 / RX 7900 XTX",  false },
    { 0x7550, kFamilyRdna4,   "Navi 48 / RX 9070 XT",   false },
};

// Shared kernel <-> userspace (RADV Darwin winsys) ABI
enum AMDGpuUserClientSelector : uint32_t {
    kSelectorGetGpuInfo   = 0,
    kSelectorAllocBoStub  = 1,
    kSelectorSubmitCsStub = 2,
    kSelectorCount        = 3,
};

struct AMDGpuInfoOut {
    uint16_t vendorId;
    uint16_t deviceId;
    uint8_t  revisionId;
    uint8_t  isApu;
    uint16_t activeStage;
    uint32_t family;
    uint32_t vramSizeMB;
    uint64_t bar0Phys;
    uint64_t bar0Size;
    uint64_t bar2Phys;
    uint64_t bar2Size;
    uint64_t bar5Phys;
    uint64_t bar5Size;
    uint32_t ipDiscoveryMagic;
    uint32_t reserved;
};

static_assert(sizeof(AMDGpuInfoOut) == 72, "AMDGpuInfoOut ABI size mismatch");

#endif // AMDGPU_DEVICE_TABLE_HPP