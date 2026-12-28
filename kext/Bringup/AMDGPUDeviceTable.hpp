// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_DEVICE_TABLE_HPP
#define AMDGPU_DEVICE_TABLE_HPP

#include <stdint.h>

static constexpr uint16_t kAMDVendorID = 0x1002;

// Linux amdgpu verified MMIO dword indices (byte offset = dwordReg * 4)
static constexpr uint32_t kMmMmIndex                 = 0x0000;
static constexpr uint32_t kMmMmData                  = 0x0001;
static constexpr uint32_t kMmMmIndexHi               = 0x0006;
static constexpr uint32_t kMmIndexVramMask           = 0x80000000u;
static constexpr uint32_t kMmRccConfigMemsize        = 0x0DE3;

static constexpr uint32_t kIpDiscoverySignature      = 0x28211407u; // BINARY_SIGNATURE
static constexpr uint32_t kIpDiscoveryTableSignature = 0x53445049u; // "IPDS"
static constexpr uint64_t kIpDiscoveryTmrOffset      = 64ULL * 1024ULL;

static constexpr uint32_t kMaxIpBaseAddresses        = 6;
static constexpr uint32_t kMaxIpBlocksPerCall        = 48;  // 3104 B total (< 4096 B IOKit inline cap)
static constexpr uint32_t kMaxStoredIpBlocks         = 128;

enum AMDGpuFamily : uint32_t {
    kFamilyUnknown = 0,
    kFamilyGfx9Apu = 1, // Vega APUs (Raven / Renoir / Cezanne / Barcelo)
    kFamilyRdna2   = 2, // Navi 2x & Rembrandt 660M/680M
    kFamilyRdna3   = 3, // Navi 3x & Phoenix/Hawk Point 780M
    kFamilyRdna4   = 4, // Navi 4x (RX 9060 / 9070 series)
};

enum AMDGpuIpReadMethod : uint8_t {
    kIpReadNone            = 0,
    kIpReadBar0Direct      = 1,
    kIpReadMmIndexIndirect = 2,
};

struct AMDGpuDeviceEntry {
    uint16_t     deviceId;
    AMDGpuFamily family;
    const char  *codename;
    bool         isApu;
};

static constexpr AMDGpuDeviceEntry kKnownDevices[] = {
    { 0x15E7, kFamilyGfx9Apu, "Barcelo / Vega iGPU",     true  },
    { 0x1638, kFamilyGfx9Apu, "Cezanne / Vega iGPU",     true  },
    { 0x1636, kFamilyGfx9Apu, "Renoir / Vega iGPU",      true  },
    { 0x1681, kFamilyRdna2,   "Rembrandt / Radeon 680M", true  },
    { 0x164D, kFamilyRdna2,   "Rembrandt-R / 680M",      true  },
    { 0x15BF, kFamilyRdna3,   "Phoenix / Radeon 780M",   true  },
    { 0x747E, kFamilyRdna3,   "Navi 32 / RX 7800 XT",    false },
    { 0x744C, kFamilyRdna3,   "Navi 31 / RX 7900 XTX",   false },
    { 0x7550, kFamilyRdna4,   "Navi 48 / RX 9070 XT",    false },
};

// Shared kernel <-> userspace (RADV Darwin winsys / amdgpu-probe) ABI
enum AMDGpuUserClientSelector : uint32_t {
    kSelectorGetGpuInfo   = 0,
    kSelectorAllocBoStub  = 1,
    kSelectorSubmitCsStub = 2,
    kSelectorGetIpBlocks  = 3,
    kSelectorCount        = 4,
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

struct AMDGpuIpBlockOut {
    uint16_t dieId;
    uint16_t hwId;
    uint8_t  instanceNumber;
    uint8_t  major;
    uint8_t  minor;
    uint8_t  revision;
    uint8_t  subRevision;
    uint8_t  variant;
    uint8_t  harvest;
    uint8_t  numBaseAddress;
    uint32_t reserved;
    uint64_t baseAddresses[kMaxIpBaseAddresses];
};

struct AMDGpuIpBlocksIn {
    uint32_t startIndex;
    uint32_t reserved;
};

struct AMDGpuIpBlocksOut {
    uint32_t totalBlocks;
    uint32_t startIndex;
    uint32_t returnedBlocks;
    uint16_t tableVersion;
    uint16_t numDies;
    uint8_t  readMethod;
    uint8_t  binaryChecksumOk;
    uint8_t  tableChecksumOk;
    uint8_t  baseAddr64Bit;
    uint32_t binarySize;
    uint64_t reserved;
    AMDGpuIpBlockOut blocks[kMaxIpBlocksPerCall];
};

static_assert(sizeof(AMDGpuInfoOut) == 72, "AMDGpuInfoOut ABI size mismatch");
static_assert(sizeof(AMDGpuIpBlockOut) == 64, "AMDGpuIpBlockOut ABI size mismatch");
static_assert(sizeof(AMDGpuIpBlocksIn) == 8, "AMDGpuIpBlocksIn ABI size mismatch");
static_assert(sizeof(AMDGpuIpBlocksOut) == 3104, "AMDGpuIpBlocksOut ABI size mismatch");
static_assert(sizeof(AMDGpuIpBlocksOut) < 4096, "AMDGpuIpBlocksOut must fit in IOKit inline output");

static inline const char *amdgpuHwIdName(uint16_t hwId) {
    switch (hwId) {
        case 1:   return "MP1";
        case 2:   return "MP2";
        case 10:  return "PWR";
        case 11:  return "GC";
        case 12:  return "VCN";      // UVD / VCN
        case 13:  return "AUDIO_AZ";
        case 14:  return "ACP";
        case 15:  return "DCI";
        case 34:  return "MMHUB";
        case 35:  return "ATHUB";
        case 40:  return "OSSSYS";
        case 41:  return "HDP";
        case 42:  return "SDMA0";
        case 43:  return "SDMA1";
        case 49:  return "SMUIO";
        case 50:  return "THM";
        case 51:  return "CLK";
        case 52:  return "UMC";
        case 108: return "NBIF";
        case 255: return "MP0";
        case 271: return "DMU";
        default:  return "UNKNOWN";
    }
}

#endif // AMDGPU_DEVICE_TABLE_HPP