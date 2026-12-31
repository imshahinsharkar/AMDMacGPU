// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_USER_CLIENT_ABI_HPP
#define AMDGPU_USER_CLIENT_ABI_HPP

#if defined(KERNEL)
#include <stdint.h>
#include <stddef.h>
#else
#include <cstdint>
#include <cstddef>
#endif

#include "AMDGPUDeviceTable.hpp"
#include "AMDGPUIPDiscovery.hpp"

static constexpr uint16_t kAMDVendorID              = 0x1002u;
static constexpr uint32_t kMaxActiveBos             = 64u;
static constexpr uint32_t kIpBlocksPerPage          = 48u;
static constexpr uint32_t kMaxIpBlocksPerCall       = kIpBlocksPerPage;
static constexpr uint32_t kMaxFenceWaitTimeoutMs    = 5000u;
static constexpr uint32_t kSelectorCount            = 9u;

static constexpr uint32_t kFamilyUnknown            = 0u;
static constexpr uint32_t kRingIdGfx0               = 0u;

static constexpr size_t   kGfxRingSizeBytes         = 64u * 1024u;
static constexpr uint32_t kGfxRingSizeDwords        = static_cast<uint32_t>(kGfxRingSizeBytes / sizeof(uint32_t));
static constexpr uint32_t kRingFlagReady            = 1u << 0;
static constexpr uint32_t kRingFlagDryRunMode       = 1u << 1;
static constexpr uint32_t kRingFlagHwDoorbell       = 1u << 2;

static constexpr uint32_t kBoDomainGart             = 1u;
static constexpr uint32_t kBoDomainVram             = 2u;
static constexpr uint64_t kMaxSingleBoSizeBytes     = 256ULL * 1024ULL * 1024ULL;
static constexpr uint32_t kBoFlagZeroInit           = 1u << 0;
static constexpr uint32_t kBoFlagCpuAccess          = 1u << 1;
static constexpr uint32_t kBoFlagMappable           = 1u << 2;

static constexpr uint32_t kCsFlagUseReleaseMem      = 1u << 0;
static constexpr uint32_t kCsFlagDryRunOnly         = 1u << 1;
static constexpr uint32_t kCsOutFlagUsedReleaseMem  = 1u << 0;
static constexpr uint32_t kCsOutFlagDoorbellRung    = 1u << 1;
static constexpr uint32_t kCsOutFlagDryRunCompleted = 1u << 2;

static constexpr uint32_t kMmMmIndex                = 0x0000u;
static constexpr uint32_t kMmMmData                 = 0x0001u;
static constexpr uint32_t kMmMmIndexHi              = 0x0018u;
static constexpr uint32_t kMmRccConfigMemsize       = 0x00D8u;
static constexpr uint32_t kMmIndexVramMask          = 0x80000000u;

static constexpr uint32_t kIpReadNone               = 0u;
static constexpr uint32_t kIpReadBar0Direct         = 1u;
static constexpr uint32_t kIpReadMmIndexIndirect    = 2u;

struct AMDGpuIpBlocksIn {
    uint32_t startIndex;
    uint32_t reserved;
};

struct AMDGpuIpBlocksOut {
    uint32_t         totalBlocks;
    uint32_t         returnedBlocks;
    uint32_t         nextIndex;
    uint32_t         tableVersion;
    uint32_t         readMethod;
    uint32_t         startIndex;
    uint32_t         numDies;
    uint32_t         binarySize;
    uint64_t         baseAddr64Bit;
    uint32_t         flags;
    uint8_t          binaryChecksumOk;
    uint8_t          tableChecksumOk;
    uint16_t         reserved16;
    AMDGpuIpBlockOut blocks[kIpBlocksPerPage];
};

struct AMDGpuMemStatsOut {
    uint64_t vramArenaStart;
    uint64_t vramArenaSize;
    uint64_t vramUsedBytes;
    uint64_t gartApertureBase;
    uint64_t gartApertureSize;
    uint64_t gartTablePhysAddr;
    uint64_t gartUsedBytes;
    uint32_t gartPteCount;
    uint32_t activeGartPtes;
    uint32_t activeBoCount;
    uint32_t allocatorReady;
    uint64_t reserved2;
};

struct AMDGpuAllocBoIn {
    uint64_t sizeBytes;
    uint32_t domain;
    uint32_t flags;
};

struct AMDGpuAllocBoOut {
    uint32_t handle;
    uint32_t domain;
    uint64_t gpuAddr;
    uint64_t alignedSize;
    uint64_t firstPhysAddr;
    uint32_t gartFirstPage;
    uint32_t pageCount;
    uint32_t boFlags;
    uint32_t reserved;
};

struct AMDGpuFreeBoIn {
    uint32_t handle;
    uint32_t reserved;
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
    uint32_t doorbellDwordOffset;
    uint32_t submitFlags;
    uint32_t reserved;
};

struct AMDGpuWaitFenceIn {
    uint64_t fenceSeq;
    uint32_t ringId;
    uint32_t timeoutMs;
};

struct AMDGpuWaitFenceOut {
    uint64_t completedFence;
    uint64_t completedSeq;
    uint32_t signaled;
    uint32_t statusFlags;
    uint32_t elapsedUs;
    uint32_t reserved;
};

struct AMDGpuRingStatsOut {
    uint32_t ringId;
    uint32_t ringMode;
    uint32_t ringDwordCapacity;
    uint32_t doorbellDwordOffset;
    uint32_t ringReady;
    uint32_t ringFlags;
    uint32_t ringSizeDwords;
    uint32_t reserved32;
    uint64_t ringGpuAddr;
    uint64_t ringPhysAddr;
    uint64_t wbGpuAddr;
    uint64_t wbPhysAddr;
    uint64_t wptrDwords;
    uint64_t rptrDwords;
    uint64_t lastSubmittedFence;
    uint64_t lastCompletedFence;
    uint64_t reserved;
};

static constexpr AMDGpuDeviceEntry kKnownDevices[] = {
    { 0x1002u, 0x15e7u, kAmddgpuFamilyVega,  1u, 9u,  0u, "Barcelo" },
    { 0x1002u, 0x1636u, kAmddgpuFamilyVega,  1u, 9u,  0u, "Renoir" },
    { 0x1002u, 0x164Cu, kAmddgpuFamilyVega,  1u, 9u,  0u, "Cezanne" },
    { 0x1002u, 0x1681u, kAmddgpuFamilyNavi2, 1u, 10u, 3u, "Rembrandt" },
    { 0x1002u, 0x73DFu, kAmddgpuFamilyNavi2, 0u, 10u, 3u, "Navi 22" },
    { 0x1002u, 0x744Cu, kAmddgpuFamilyNavi3, 0u, 11u, 0u, "Navi 31" },
    { 0x1002u, 0x747Eu, kAmddgpuFamilyNavi3, 0u, 11u, 0u, "Navi 32" },
    { 0x1002u, 0x7480u, kAmddgpuFamilyNavi3, 0u, 11u, 0u, "Navi 33" },
};

static inline const char *amdgpuHwIdName(uint32_t hwId) {
    switch (hwId) {
        case 1u:  return "MP1";
        case 2u:  return "MP0";
        case 8u:  return "GC";
        case 11u: return "SDMA0";
        case 12u: return "DCN";
        default:  return "IP";
    }
}

static_assert(sizeof(AMDGpuIpBlocksOut) >= 3104, "AMDGpuIpBlocksOut size too small");
static_assert(sizeof(AMDGpuMemStatsOut) == 80,   "AMDGpuMemStatsOut size mismatch");
static_assert(sizeof(AMDGpuAllocBoIn) == 16,     "AMDGpuAllocBoIn size mismatch");
static_assert(sizeof(AMDGpuSubmitCsIn) == 24,    "AMDGpuSubmitCsIn size mismatch");
static_assert(sizeof(AMDGpuWaitFenceIn) == 16,   "AMDGpuWaitFenceIn size mismatch");
static_assert(sizeof(AMDGpuRingStatsOut) == 104, "AMDGpuRingStatsOut size mismatch");

#endif // AMDGPU_USER_CLIENT_ABI_HPP