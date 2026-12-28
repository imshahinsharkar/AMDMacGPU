// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_DEVICE_TABLE_HPP
#define AMDGPU_DEVICE_TABLE_HPP

#include <stdint.h>

static constexpr uint16_t kAMDVendorID = 0x1002;

// Linux amdgpu verified MMIO dword indices (byte offset = dwordReg * 4)
static constexpr uint32_t kMmMmIndex                 = 0x0000u;
static constexpr uint32_t kMmMmData                  = 0x0001u;
static constexpr uint32_t kMmMmIndexHi               = 0x0006u;
static constexpr uint32_t kMmIndexVramMask           = 0x80000000u;
static constexpr uint32_t kMmRccConfigMemsize        = 0x0DE3u;

// IP Discovery TMR constants
static constexpr uint32_t kIpDiscoverySignature      = 0x28211407u; // BINARY_SIGNATURE
static constexpr uint32_t kIpDiscoveryTableSignature = 0x53445049u; // "IPDS"
static constexpr uint64_t kIpDiscoveryTmrOffset      = 64ULL * 1024ULL;

static constexpr uint32_t kMaxIpBaseAddresses        = 6;
static constexpr uint32_t kMaxIpBlocksPerCall        = 48;  // 3104 B total (< 4096 B IOKit inline cap)
static constexpr uint32_t kMaxStoredIpBlocks         = 128;

// NBIF / NBIO SMN indirect access register offsets (relative to NBIF segment 0)
static constexpr uint32_t kNbioPcieIndex2Std         = 0x000Eu;
static constexpr uint32_t kNbioPcieData2Std          = 0x000Fu;
static constexpr uint32_t kNbioPcieIndex2V711        = 0x800Eu; // NBIO v7.11 (some Phoenix/Hawk Point)
static constexpr uint32_t kNbioPcieData2V711         = 0x800Fu;

// MP0 (PSP) MMIO dword offsets relative to IP Discovery MP0 baseAddresses[0]
static constexpr uint32_t kMp0C2pMsg33Offset         = 0x0061u; // PSP boot status
static constexpr uint32_t kMp0C2pMsg35Offset         = 0x0063u; // PSP bootloader status (bit 31 = ready)
static constexpr uint32_t kMp0C2pMsg81Offset         = 0x0091u; // PSP sOS sign-of-life counter
static constexpr uint32_t kPspBootloaderReadyMask    = 0x80000000u;

// MP1 (SMU) MMIO dword offsets relative to IP Discovery MP1 baseAddresses[0]
static constexpr uint32_t kMp1C2pMsg82Offset         = 0x0292u; // SMU argument / status
static constexpr uint32_t kMp1C2pMsg90Offset         = 0x029Au; // SMU response (1 = OK / ready)

// MP1 (SMU) SMN byte addresses: MP1_Public (0x03B00000) | smnMP1_*
static constexpr uint32_t kSmnMp1PublicBase          = 0x03B00000u;
static constexpr uint32_t kSmnMp1FwFlagsAddrV11      = kSmnMp1PublicBase | 0x03010024u; // RDNA / MP1 v11+
static constexpr uint32_t kSmnMp1FwFlagsAddrV9       = kSmnMp1PublicBase | 0x03010028u; // Vega / PSP v3.1
static constexpr uint32_t kSmnMp1PubCtrlAddr         = kSmnMp1PublicBase | 0x03010B14u;
static constexpr uint32_t kMp1FwFlagsIntrEnMask      = 0x00000001u;
static constexpr uint32_t kMp1PubCtrlResetMask       = 0x00000001u;

// Milestone 2: BO Allocator & GART constants
static constexpr uint64_t kGpuPageSize               = 4096ULL;
static constexpr uint64_t kGartDefaultApertureBase   = 0x0000000100000000ULL; // 4 GiB GPU VA base
static constexpr uint64_t kGartDefaultApertureSize   = 128ULL * 1024ULL * 1024ULL; // 128 MiB -> 32768 PTEs (256 KiB)
static constexpr uint64_t kMaxSingleBoSizeBytes      = 64ULL * 1024ULL * 1024ULL;  // 64 MiB safety cap per BO
static constexpr uint32_t kMaxActiveBos              = 128;

// Milestone 3: PM4 Ring & Fence constants
static constexpr uint32_t kRingIdGfx0                = 0u;
static constexpr uint32_t kGfxRingSizeBytes          = 64u * 1024u;        // 64 KiB ring buffer
static constexpr uint32_t kGfxRingSizeDwords         = kGfxRingSizeBytes / 4u; // 16384 dwords (power of 2)
static constexpr uint32_t kMaxFenceWaitTimeoutMs     = 5000u;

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
    kSelectorAllocBo      = 1,
    kSelectorSubmitCs     = 2,
    kSelectorGetIpBlocks  = 3,
    kSelectorGetFwStatus  = 4,
    kSelectorFreeBo       = 5,
    kSelectorGetMemStats  = 6,
    kSelectorWaitFence    = 7,
    kSelectorGetRingStats = 8,
    kSelectorCount        = 9,
};

enum AMDGpuFwProbeFlags : uint32_t {
    kFwFlagProbed             = 1u << 0,
    kFwFlagMmioAvailable      = 1u << 1,
    kFwFlagSmnAttempted       = 1u << 2,
    kFwFlagSmnSkippedApu      = 1u << 3,
    kFwFlagPspBootloaderReady = 1u << 4, // MP0_C2PMSG_35 bit 31 set
    kFwFlagPspSosAlive        = 1u << 5, // MP0_C2PMSG_81 non-zero & != 0xFFFFFFFF
    kFwFlagSmuFwInterruptsEn  = 1u << 6, // MP1_FIRMWARE_FLAGS bit 0 set
    kFwFlagSmuResponseReady   = 1u << 7, // MP1_C2PMSG_90 == 1
    kFwFlagSmuInReset         = 1u << 8, // MP1_PUB_CTRL bit 0 set
};

enum AMDGpuBoDomain : uint32_t {
    kBoDomainGart = 1, // Host RAM mapped into GPU GART aperture
    kBoDomainVram = 2, // Device VRAM carved out of safe middle arena
};

enum AMDGpuBoFlags : uint32_t {
    kBoFlagCpuAccess = 1u << 0, // Request CPU mappability via IOConnectMapMemory64
    kBoFlagZeroInit  = 1u << 1, // Zero-initialize backing memory on allocation
    kBoFlagMappable  = 1u << 8, // Output flag: handle can be passed to IOConnectMapMemory64
};

enum AMDGpuCsFlags : uint32_t {
    kCsFlagUseReleaseMem      = 1u << 0, // Input: emit PACKET3_RELEASE_MEM instead of PACKET3_WRITE_DATA
    kCsFlagDryRunOnly         = 1u << 1, // Input: force staging completion even if hw doorbell is active
    kCsOutFlagDryRunCompleted = 1u << 8, // Output: fence completed in dry-run/staging mode
    kCsOutFlagDoorbellRung    = 1u << 9, // Output: 64-bit BAR2 doorbell was written
    kCsOutFlagUsedReleaseMem  = 1u << 10, // Output: PACKET3_RELEASE_MEM was emitted for fence
};

enum AMDGpuRingFlags : uint32_t {
    kRingFlagReady      = 1u << 0,
    kRingFlagDryRunMode = 1u << 1,
    kRingFlagHwDoorbell = 1u << 2,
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

struct AMDGpuFwStatusOut {
    uint32_t probeFlags;
    uint32_t activeStage;
    uint8_t  nbifMajor;
    uint8_t  nbifMinor;
    uint8_t  mp0Major;
    uint8_t  mp0Minor;
    uint8_t  mp1Major;
    uint8_t  mp1Minor;
    uint16_t reserved0;
    uint32_t pcieIndex2Reg;
    uint32_t pcieData2Reg;
    uint32_t mp0BaseDword;
    uint32_t mp1BaseDword;
    uint32_t smnMp1FwFlagsAddr;
    uint32_t smnMp1PubCtrlAddr;
    uint32_t mp0C2pMsg33;
    uint32_t mp0C2pMsg35;
    uint32_t mp0C2pMsg81;
    uint32_t mp1C2pMsg82;
    uint32_t mp1C2pMsg90;
    uint32_t smnMp1FwFlags;
    uint32_t smnMp1PubCtrl;
    uint32_t reserved1;
};

struct AMDGpuAllocBoIn {
    uint64_t sizeBytes;
    uint32_t domain;
    uint32_t flags;
};

struct AMDGpuAllocBoOut {
    uint32_t handle;
    uint32_t domain;
    uint64_t alignedSize;
    uint64_t gpuAddr;
    uint64_t firstPhysAddr;
    uint32_t pageCount;
    uint32_t boFlags;
};

struct AMDGpuFreeBoIn {
    uint32_t handle;
    uint32_t reserved;
};

struct AMDGpuMemStatsOut {
    uint32_t allocatorReady;
    uint32_t activeBoCount;
    uint64_t vramArenaStart;
    uint64_t vramArenaSize;
    uint64_t vramUsedBytes;
    uint64_t gartApertureBase;
    uint64_t gartApertureSize;
    uint64_t gartUsedBytes;
    uint64_t gartTablePhysAddr;
    uint32_t gartPteCount;
    uint32_t activeGartPtes;
};

struct AMDGpuSubmitCsIn {
    uint32_t ringId;
    uint32_t ibBoHandle;
    uint32_t ibByteOffset;
    uint32_t ibDwordCount;
    uint32_t flags;
    uint32_t reserved;
};

struct AMDGpuSubmitCsOut {
    uint64_t fenceSeq;
    uint64_t ringWptrBefore;
    uint64_t ringWptrAfter;
    uint32_t dwordsEmitted;
    uint32_t submitFlags;
};

struct AMDGpuWaitFenceIn {
    uint64_t fenceSeq;
    uint32_t ringId;
    uint32_t timeoutMs;
};

struct AMDGpuWaitFenceOut {
    uint64_t completedSeq;
    uint32_t signaled;
    uint32_t elapsedUs;
    uint32_t statusFlags;
    uint32_t reserved;
};

struct AMDGpuRingStatsOut {
    uint32_t ringReady;
    uint32_t ringFlags;
    uint32_t ringSizeDwords;
    uint32_t doorbellDwordOffset;
    uint64_t ringGpuAddr;
    uint64_t ringPhysAddr;
    uint64_t wbGpuAddr;
    uint64_t wbPhysAddr;
    uint64_t wptrDwords;
    uint64_t rptrDwords;
    uint64_t lastSubmittedFence;
    uint64_t lastCompletedFence;
};

static_assert(sizeof(AMDGpuInfoOut) == 72, "AMDGpuInfoOut ABI size mismatch");
static_assert(sizeof(AMDGpuIpBlockOut) == 64, "AMDGpuIpBlockOut ABI size mismatch");
static_assert(sizeof(AMDGpuIpBlocksIn) == 8, "AMDGpuIpBlocksIn ABI size mismatch");
static_assert(sizeof(AMDGpuIpBlocksOut) == 3104, "AMDGpuIpBlocksOut ABI size mismatch");
static_assert(sizeof(AMDGpuIpBlocksOut) < 4096, "AMDGpuIpBlocksOut must fit in IOKit inline output");
static_assert(sizeof(AMDGpuFwStatusOut) == 72, "AMDGpuFwStatusOut ABI size mismatch");
static_assert(sizeof(AMDGpuAllocBoIn) == 16, "AMDGpuAllocBoIn ABI size mismatch");
static_assert(sizeof(AMDGpuAllocBoOut) == 40, "AMDGpuAllocBoOut ABI size mismatch");
static_assert(sizeof(AMDGpuFreeBoIn) == 8, "AMDGpuFreeBoIn ABI size mismatch");
static_assert(sizeof(AMDGpuMemStatsOut) == 72, "AMDGpuMemStatsOut ABI size mismatch");
static_assert(sizeof(AMDGpuSubmitCsIn) == 24, "AMDGpuSubmitCsIn ABI size mismatch");
static_assert(sizeof(AMDGpuSubmitCsOut) == 32, "AMDGpuSubmitCsOut ABI size mismatch");
static_assert(sizeof(AMDGpuWaitFenceIn) == 16, "AMDGpuWaitFenceIn ABI size mismatch");
static_assert(sizeof(AMDGpuWaitFenceOut) == 24, "AMDGpuWaitFenceOut ABI size mismatch");
static_assert(sizeof(AMDGpuRingStatsOut) == 80, "AMDGpuRingStatsOut ABI size mismatch");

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