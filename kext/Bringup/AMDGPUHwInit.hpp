// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_HW_INIT_HPP
#define AMDGPU_HW_INIT_HPP

#include <stddef.h>
#include <stdint.h>
#include "AMDGPUDeviceTable.hpp"
#include "AMDGPUIPDiscovery.hpp"

// New UserClient selector for M6 telemetry (preserves existing selectors 0-8)
static constexpr uint32_t kM6SelectorGetStatus = 9u;

// GPU MC / physical address constraints
static constexpr uint64_t kM6MaxMcAddr         = 0x0000FFFFFFFFFFFFULL; // 48-bit
static constexpr uint64_t kM6PageSizeBytes     = 4096ULL;
static constexpr uint32_t kM6MinCpRingBytes    = 4096u;
static constexpr uint32_t kM6MaxCpRingBytes    = 4u * 1024u * 1024u;
static constexpr uint32_t kM6MinIhRingBytes    = 4096u;
static constexpr uint32_t kM6MaxIhRingBytes    = 1024u * 1024u;
static constexpr uint32_t kM6InvalidMsiIndex   = 0xFFFFFFFFu;

// Bounded polling limits
static constexpr uint32_t kM6VmInvPollMaxIters = 200u;
static constexpr uint32_t kM6VmInvPollDelayUs  = 10u;

// Nominal VM_CONTEXT0 / PTE control bits (verify per ASIC *_sh_mask.h before live writes)
static constexpr uint32_t kVmPteValidBit       = 1u << 0;
static constexpr uint32_t kVmPteSystemBit      = 1u << 1;
static constexpr uint32_t kVmCtx0CntlEnableBit = 1u << 0;
static constexpr uint32_t kVmCtx0CntlFlatGart  = kVmCtx0CntlEnableBit; // depth=0 (1-level GART)
static constexpr uint32_t kVmInvReqVmid0Mask   = 1u << 0;
static constexpr uint32_t kVmInvReqVmid0Flush  = kVmInvReqVmid0Mask | (1u << 18); // VMID0 + L2 PTE inv
static constexpr uint32_t kVmInvAckVmid0Mask   = 1u << 0;

// Nominal CP/GFX0 ring & doorbell bits (verify per ASIC gc_*_sh_mask.h before live writes)
static constexpr uint32_t kCpMeHaltMask        = (1u << 24) | (1u << 26) | (1u << 28); // CE|PFP|ME
static constexpr uint32_t kCpRbCntlNoUpdateBit = 1u << 27;
static constexpr uint32_t kCpRbCntlRptrWrEnBit = 1u << 31;
static constexpr uint32_t kCpRbDoorbellEnBit   = 1u << 30;
static constexpr uint32_t kCpRbDoorbellOffMask = 0x3FFFFFFCu;
static constexpr uint32_t kCpDefaultRbBlkSz    = 9u;

// Nominal OSSSYS IH ring bits (verify per ASIC osssys_*_sh_mask.h before live writes)
static constexpr uint32_t kIhRbCntlEnableBit   = 1u << 0;
static constexpr uint32_t kIhRbCntlWptrWbEnBit = 1u << 16;
static constexpr uint32_t kIhCntlIntrEnBit     = 1u << 0;

// AMDGpuM6StatusOut::m6Flags bits
static constexpr uint32_t kM6FlagVmDryRun          = 1u << 0;
static constexpr uint32_t kM6FlagVmLive            = 1u << 1;
static constexpr uint32_t kM6FlagVmInvalidated     = 1u << 2;
static constexpr uint32_t kM6FlagVmMmhubProgrammed = 1u << 3;
static constexpr uint32_t kM6FlagCpDryRun          = 1u << 4;
static constexpr uint32_t kM6FlagCpLive            = 1u << 5;
static constexpr uint32_t kM6FlagCpDoorbellArmed   = 1u << 6;
static constexpr uint32_t kM6FlagIhDryRun          = 1u << 7;
static constexpr uint32_t kM6FlagIhLive            = 1u << 8;
static constexpr uint32_t kM6FlagMsiRegistered     = 1u << 9;

enum AMDGpuGfxGen : uint32_t {
    kGfxGenUnknown = 0u,
    kGfxGen9       = 9u,
    kGfxGen10      = 10u,
    kGfxGen11      = 11u,
    kGfxGen12      = 12u,
};

enum AMDGpuM6StatusCode : int32_t {
    kM6Ok              = 0,
    kM6OkDryRun        = 1,
    kM6ErrInvalidArg   = -1,
    kM6ErrDeadMmio     = -2,
    kM6ErrUnaligned    = -3,
    kM6ErrOutOfBounds  = -4,
    kM6ErrTimeout      = -5,
    kM6ErrVerifyFailed = -6,
    kM6ErrUnsupported  = -7,
};

struct AMDGpuMmioOps {
    void *ctx;
    uint32_t (*read32)(void *ctx, uint32_t dwordReg);
    void (*write32)(void *ctx, uint32_t dwordReg, uint32_t value);
    void (*delayUs)(void *ctx, uint32_t microseconds);
};

// Nominal baseline dword offsets relative to IP Discovery baseAddresses[0] for
// GC (hwId 11), MMHUB (hwId 34), and OSSSYS (hwId 40).
// Always verify against the target ASIC's Linux asic_reg headers before live writes.
struct AMDGpuHwInitProfile {
    AMDGpuGfxGen gen;
    const char  *name;
    uint32_t     ivEntryBytes; // 16 B (GFX9 IH v3/v4) or 32 B (GFX10-12 IH v5/v6)

    // GC VM_CONTEXT0 (relative to GC base0)
    uint32_t gcVmCtx0Cntl;
    uint32_t gcVmCtx0PtBaseLo;
    uint32_t gcVmCtx0PtBaseHi;
    uint32_t gcVmCtx0StartAddrLo;
    uint32_t gcVmCtx0StartAddrHi;
    uint32_t gcVmCtx0EndAddrLo;
    uint32_t gcVmCtx0EndAddrHi;
    uint32_t gcVmInvEng0Req;
    uint32_t gcVmInvEng0Ack;

    // MMHUB VM_CONTEXT0 (relative to MMHUB base0)
    uint32_t mmhubVmCtx0Cntl;
    uint32_t mmhubVmCtx0PtBaseLo;
    uint32_t mmhubVmCtx0PtBaseHi;
    uint32_t mmhubVmCtx0StartAddrLo;
    uint32_t mmhubVmCtx0StartAddrHi;
    uint32_t mmhubVmCtx0EndAddrLo;
    uint32_t mmhubVmCtx0EndAddrHi;

    // CP/GFX0 ring & ME control (relative to GC base0)
    uint32_t cpRb0Base;
    uint32_t cpRb0BaseHi;
    uint32_t cpRb0Cntl;
    uint32_t cpRb0RptrAddr;
    uint32_t cpRb0RptrAddrHi;
    uint32_t cpRb0Wptr;
    uint32_t cpRb0WptrHi;
    uint32_t cpRb0DoorbellCtrl;
    uint32_t cpRb0DoorbellRangeLower;
    uint32_t cpRb0DoorbellRangeUpper;
    uint32_t cpMeCntl;
    uint32_t cpRbVmId;

    // OSSSYS Interrupt Handler ring (relative to OSSSYS base0)
    uint32_t ihRbCntl;
    uint32_t ihRbBase;
    uint32_t ihRbBaseHi;
    uint32_t ihRbRptr;
    uint32_t ihRbWptr;
    uint32_t ihRbWptrAddrLo;
    uint32_t ihRbWptrAddrHi;
    uint32_t ihCntl;
    uint32_t ihDoorbellRptr;
};

static constexpr AMDGpuHwInitProfile kHwInitProfiles[] = {
    // GFX9 (Vega APUs: Renoir / Cezanne / Barcelo) — nominal baseline offsets
    {
        kGfxGen9, "GFX9", 16u,
        0x1480u, 0x1490u, 0x1491u, 0x14A0u, 0x14A1u, 0x14B0u, 0x14B1u, 0x1470u, 0x1478u,
        0x0480u, 0x0490u, 0x0491u, 0x04A0u, 0x04A1u, 0x04B0u, 0x04B1u,
        0x2000u, 0x2001u, 0x2002u, 0x2003u, 0x2004u, 0x2005u, 0x2006u,
        0x2009u, 0x200Au, 0x200Bu, 0x20F4u, 0x2050u,
        0x0080u, 0x0081u, 0x0082u, 0x0083u, 0x0084u, 0x0085u, 0x0086u, 0x0088u, 0x0089u,
    },
    // GFX10 (RDNA 1 / RDNA 2 / Rembrandt) — nominal baseline offsets
    {
        kGfxGen10, "GFX10", 32u,
        0x1580u, 0x1590u, 0x1591u, 0x15A0u, 0x15A1u, 0x15B0u, 0x15B1u, 0x1570u, 0x1578u,
        0x0500u, 0x0510u, 0x0511u, 0x0520u, 0x0521u, 0x0530u, 0x0531u,
        0x2100u, 0x2101u, 0x2102u, 0x2103u, 0x2104u, 0x2105u, 0x2106u,
        0x2109u, 0x210Au, 0x210Bu, 0x21F4u, 0x2150u,
        0x0180u, 0x0181u, 0x0182u, 0x0183u, 0x0184u, 0x0185u, 0x0186u, 0x0188u, 0x0189u,
    },
    // GFX11 (RDNA 3: Navi 31/32/33, Phoenix) — nominal baseline offsets
    {
        kGfxGen11, "GFX11", 32u,
        0x1680u, 0x1690u, 0x1691u, 0x16A0u, 0x16A1u, 0x16B0u, 0x16B1u, 0x1670u, 0x1678u,
        0x0600u, 0x0610u, 0x0611u, 0x0620u, 0x0621u, 0x0630u, 0x0631u,
        0x2200u, 0x2201u, 0x2202u, 0x2203u, 0x2204u, 0x2205u, 0x2206u,
        0x2209u, 0x220Au, 0x220Bu, 0x22F4u, 0x2250u,
        0x0180u, 0x0181u, 0x0182u, 0x0183u, 0x0184u, 0x0185u, 0x0186u, 0x0188u, 0x0189u,
    },
    // GFX12 (RDNA 4: Navi 48) — nominal baseline offsets
    {
        kGfxGen12, "GFX12", 32u,
        0x1780u, 0x1790u, 0x1791u, 0x17A0u, 0x17A1u, 0x17B0u, 0x17B1u, 0x1770u, 0x1778u,
        0x0700u, 0x0710u, 0x0711u, 0x0720u, 0x0721u, 0x0730u, 0x0731u,
        0x2300u, 0x2301u, 0x2302u, 0x2303u, 0x2304u, 0x2305u, 0x2306u,
        0x2309u, 0x230Au, 0x230Bu, 0x23F4u, 0x2350u,
        0x0180u, 0x0181u, 0x0182u, 0x0183u, 0x0184u, 0x0185u, 0x0186u, 0x0188u, 0x0189u,
    },
};

struct AMDGpuHwInitOverrides {
    bool     hasGcVmCntl;
    bool     hasCpRb0Base;
    bool     hasCpMeCntl;
    bool     hasIhRbCntl;
    bool     hasMeHaltMask;
    uint32_t gcVmCntlOff;
    uint32_t cpRb0BaseOff;
    uint32_t cpMeCntlOff;
    uint32_t ihRbCntlOff;
    uint32_t meHaltMask;
};

struct AMDGpuHwInitRegs {
    bool     gcValid;
    bool     mmhubValid;
    bool     osssysValid;
    uint8_t  gcMajor;
    uint8_t  gcMinor;
    uint8_t  reserved[3];
    uint32_t gcBaseDword;
    uint32_t mmhubBaseDword;
    uint32_t osssysBaseDword;
    uint32_t meHaltMask;
    uint32_t ivEntryBytes;

    // Resolved absolute BAR5 dword offsets
    uint32_t gcVmCtx0Cntl;
    uint32_t gcVmCtx0PtBaseLo;
    uint32_t gcVmCtx0PtBaseHi;
    uint32_t gcVmCtx0StartAddrLo;
    uint32_t gcVmCtx0StartAddrHi;
    uint32_t gcVmCtx0EndAddrLo;
    uint32_t gcVmCtx0EndAddrHi;
    uint32_t gcVmInvEng0Req;
    uint32_t gcVmInvEng0Ack;

    uint32_t mmhubVmCtx0Cntl;
    uint32_t mmhubVmCtx0PtBaseLo;
    uint32_t mmhubVmCtx0PtBaseHi;
    uint32_t mmhubVmCtx0StartAddrLo;
    uint32_t mmhubVmCtx0StartAddrHi;
    uint32_t mmhubVmCtx0EndAddrLo;
    uint32_t mmhubVmCtx0EndAddrHi;

    uint32_t cpRb0Base;
    uint32_t cpRb0BaseHi;
    uint32_t cpRb0Cntl;
    uint32_t cpRb0RptrAddr;
    uint32_t cpRb0RptrAddrHi;
    uint32_t cpRb0Wptr;
    uint32_t cpRb0WptrHi;
    uint32_t cpRb0DoorbellCtrl;
    uint32_t cpRb0DoorbellRangeLower;
    uint32_t cpRb0DoorbellRangeUpper;
    uint32_t cpMeCntl;
    uint32_t cpRbVmId;

    uint32_t ihRbCntl;
    uint32_t ihRbBase;
    uint32_t ihRbBaseHi;
    uint32_t ihRbRptr;
    uint32_t ihRbWptr;
    uint32_t ihRbWptrAddrLo;
    uint32_t ihRbWptrAddrHi;
    uint32_t ihCntl;
    uint32_t ihDoorbellRptr;
};

struct AMDGpuVmCtx0Config {
    uint64_t ptBasePhys;
    uint64_t apertureBase;
    uint64_t apertureSize;
    bool     systemRamPt;
    uint32_t cntlOverride; // 0 => kVmCtx0CntlFlatGart
};

struct AMDGpuVmCtx0Program {
    bool     valid;
    uint64_t ptBasePhys;
    uint64_t apertureBase;
    uint64_t apertureEndInclusive;
    uint32_t ptBaseLo;
    uint32_t ptBaseHi;
    uint32_t startAddrLo;
    uint32_t startAddrHi;
    uint32_t endAddrLo;
    uint32_t endAddrHi;
    uint32_t cntlEnableVal;
};

struct AMDGpuCpRingConfig {
    uint64_t ringGpuAddr;
    uint64_t wbRptrGpuAddr;
    uint32_t ringSizeBytes;
    uint32_t rbBlkSz;             // 0 => kCpDefaultRbBlkSz (9)
    uint32_t doorbellDwordOffset;
    bool     enableRptrWriteback;
    bool     noUpdate;
};

struct AMDGpuCpRingProgram {
    bool     valid;
    uint64_t ringGpuAddr;
    uint64_t wbRptrGpuAddr;
    uint32_t ringSizeBytes;
    uint32_t rb0Base;
    uint32_t rb0BaseHi;
    uint32_t rb0Cntl;
    uint32_t rptrAddrLo;
    uint32_t rptrAddrHi;
    uint32_t doorbellCtrl;
    uint32_t doorbellRangeLower;
    uint32_t doorbellRangeUpper;
};

struct AMDGpuIhRingConfig {
    uint64_t ihRingPhysAddr;
    uint64_t ihWptrPhysAddr;
    uint32_t ringSizeBytes;
    uint32_t ivEntryBytes; // 16 or 32
    uint32_t cntlOverride; // 0 => kIhCntlIntrEnBit
};

struct AMDGpuIhRingProgram {
    bool     valid;
    uint64_t ihRingPhysAddr;
    uint64_t ihWptrPhysAddr;
    uint32_t ringSizeBytes;
    uint32_t ivEntryBytes;
    uint32_t ihBase;
    uint32_t ihBaseHi;
    uint32_t wptrAddrLo;
    uint32_t wptrAddrHi;
    uint32_t rbCntlDisabled;
    uint32_t rbCntlEnabled;
    uint32_t ihCntlEnabled;
};

struct AMDGpuIhDecodedIv {
    uint8_t  clientId;
    uint8_t  srcId;
    uint8_t  ringId;
    uint8_t  vmId;
    uint16_t pasId;
    uint16_t reserved;
    uint64_t timestamp;
    uint32_t srcData[4];
};

// ABI-locked telemetry struct returned by UserClient selector 9 (kM6SelectorGetStatus)
struct AMDGpuM6StatusOut {
    uint32_t m6Flags;
    uint32_t activeGfxGen;
    uint32_t gcBaseDword;
    uint32_t mmhubBaseDword;
    uint32_t osssysBaseDword;
    int32_t  lastVmStatus;
    int32_t  lastCpStatus;
    int32_t  lastIhStatus;
    uint64_t vmPtBasePhys;
    uint64_t vmApertureStart;
    uint64_t vmApertureEndInclusive;
    uint64_t cpRingGpuAddr;
    uint64_t cpRptrWbGpuAddr;
    uint32_t cpRingSizeBytes;
    uint32_t cpRb0CntlStaged;
    uint32_t vmCtx0CntlStaged;
    uint32_t ihRbCntlStaged;
    uint32_t msiIndex;
    uint32_t msiInterruptCount;
    uint32_t ihWptrBytes;
    uint32_t ihRptrBytes;
    uint32_t ihLastClientSrc; // (vmId<<24) | (ringId<<16) | (srcId<<8) | clientId
    uint32_t ihLastSrcData0;
    uint32_t vmInvalidatePolls;
    uint32_t reserved;
};

static_assert(sizeof(AMDGpuM6StatusOut) == 120, "AMDGpuM6StatusOut ABI size mismatch");
static_assert(alignof(AMDGpuM6StatusOut) == 8, "AMDGpuM6StatusOut ABI alignment mismatch");
static_assert(offsetof(AMDGpuM6StatusOut, vmPtBasePhys) == 32, "vmPtBasePhys offset mismatch");
static_assert(offsetof(AMDGpuM6StatusOut, cpRingSizeBytes) == 72, "cpRingSizeBytes offset mismatch");
static_assert(offsetof(AMDGpuM6StatusOut, msiIndex) == 88, "msiIndex offset mismatch");
static_assert(offsetof(AMDGpuM6StatusOut, reserved) == 116, "reserved offset mismatch");

static inline bool amdgpuIsPowerOfTwoU32(uint32_t v) {
    return v != 0u && (v & (v - 1u)) == 0u;
}

static inline uint32_t amdgpuLog2Pow2U32(uint32_t v) {
    uint32_t shift = 0u;
    while ((v >> shift) > 1u) {
        ++shift;
    }
    return shift;
}

static inline const AMDGpuHwInitProfile *amdgpuSelectHwInitProfile(uint8_t gcMajor) {
    AMDGpuGfxGen target = kGfxGenUnknown;
    if (gcMajor == 9u)       target = kGfxGen9;
    else if (gcMajor == 10u) target = kGfxGen10;
    else if (gcMajor == 11u) target = kGfxGen11;
    else if (gcMajor == 12u) target = kGfxGen12;
    else return nullptr;

    const size_t count = sizeof(kHwInitProfiles) / sizeof(kHwInitProfiles[0]);
    for (size_t i = 0; i < count; ++i) {
        if (kHwInitProfiles[i].gen == target) return &kHwInitProfiles[i];
    }
    return nullptr;
}

static inline void amdgpuResetM6Status(AMDGpuM6StatusOut *out) {
    if (!out) return;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));
    out->lastVmStatus = kM6OkDryRun;
    out->lastCpStatus = kM6OkDryRun;
    out->lastIhStatus = kM6OkDryRun;
    out->msiIndex     = kM6InvalidMsiIndex;
}

static inline AMDGpuM6StatusCode amdgpuResolveHwInitRegs(const AMDGpuIpDiscoveryResult *ip,
                                                         const AMDGpuHwInitOverrides &ov,
                                                         AMDGpuHwInitRegs *out,
                                                         const AMDGpuHwInitProfile **profileOut) {
    if (profileOut) *profileOut = nullptr;
    if (!ip || !out) return kM6ErrInvalidArg;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));

    for (uint32_t i = 0u; i < ip->totalBlocks; ++i) {
        const AMDGpuIpBlockOut &b = ip->blocks[i];
        if (b.dieId != 0 || b.instanceNumber != 0 || b.numBaseAddress == 0) continue;

        if (b.hwId == 11u && !out->gcValid) { // GC
            out->gcValid     = true;
            out->gcMajor     = b.major;
            out->gcMinor     = b.minor;
            out->gcBaseDword = static_cast<uint32_t>(b.baseAddresses[0]);
        } else if (b.hwId == 34u && !out->mmhubValid) { // MMHUB
            out->mmhubValid     = true;
            out->mmhubBaseDword = static_cast<uint32_t>(b.baseAddresses[0]);
        } else if (b.hwId == 40u && !out->osssysValid) { // OSSSYS
            out->osssysValid     = true;
            out->osssysBaseDword = static_cast<uint32_t>(b.baseAddresses[0]);
        }
    }

    if (!out->gcValid) return kM6ErrUnsupported;

    const AMDGpuHwInitProfile *p = amdgpuSelectHwInitProfile(out->gcMajor);
    if (!p) return kM6ErrUnsupported;
    if (profileOut) *profileOut = p;

    const uint32_t gc = out->gcBaseDword;
    const uint32_t mm = out->mmhubBaseDword;
    const uint32_t os = out->osssysBaseDword;

    out->meHaltMask   = ov.hasMeHaltMask ? ov.meHaltMask : kCpMeHaltMask;
    out->ivEntryBytes = p->ivEntryBytes;

    out->gcVmCtx0Cntl        = gc + (ov.hasGcVmCntl ? ov.gcVmCntlOff : p->gcVmCtx0Cntl);
    out->gcVmCtx0PtBaseLo    = gc + p->gcVmCtx0PtBaseLo;
    out->gcVmCtx0PtBaseHi    = gc + p->gcVmCtx0PtBaseHi;
    out->gcVmCtx0StartAddrLo = gc + p->gcVmCtx0StartAddrLo;
    out->gcVmCtx0StartAddrHi = gc + p->gcVmCtx0StartAddrHi;
    out->gcVmCtx0EndAddrLo   = gc + p->gcVmCtx0EndAddrLo;
    out->gcVmCtx0EndAddrHi   = gc + p->gcVmCtx0EndAddrHi;
    out->gcVmInvEng0Req      = gc + p->gcVmInvEng0Req;
    out->gcVmInvEng0Ack      = gc + p->gcVmInvEng0Ack;

    if (out->mmhubValid) {
        out->mmhubVmCtx0Cntl        = mm + p->mmhubVmCtx0Cntl;
        out->mmhubVmCtx0PtBaseLo    = mm + p->mmhubVmCtx0PtBaseLo;
        out->mmhubVmCtx0PtBaseHi    = mm + p->mmhubVmCtx0PtBaseHi;
        out->mmhubVmCtx0StartAddrLo = mm + p->mmhubVmCtx0StartAddrLo;
        out->mmhubVmCtx0StartAddrHi = mm + p->mmhubVmCtx0StartAddrHi;
        out->mmhubVmCtx0EndAddrLo   = mm + p->mmhubVmCtx0EndAddrLo;
        out->mmhubVmCtx0EndAddrHi   = mm + p->mmhubVmCtx0EndAddrHi;
    }

    out->cpRb0Base               = gc + (ov.hasCpRb0Base ? ov.cpRb0BaseOff : p->cpRb0Base);
    out->cpRb0BaseHi             = gc + p->cpRb0BaseHi;
    out->cpRb0Cntl               = gc + p->cpRb0Cntl;
    out->cpRb0RptrAddr           = gc + p->cpRb0RptrAddr;
    out->cpRb0RptrAddrHi         = gc + p->cpRb0RptrAddrHi;
    out->cpRb0Wptr               = gc + p->cpRb0Wptr;
    out->cpRb0WptrHi             = gc + p->cpRb0WptrHi;
    out->cpRb0DoorbellCtrl       = gc + p->cpRb0DoorbellCtrl;
    out->cpRb0DoorbellRangeLower = gc + p->cpRb0DoorbellRangeLower;
    out->cpRb0DoorbellRangeUpper = gc + p->cpRb0DoorbellRangeUpper;
    out->cpMeCntl                = gc + (ov.hasCpMeCntl ? ov.cpMeCntlOff : p->cpMeCntl);
    out->cpRbVmId                = gc + p->cpRbVmId;

    if (out->osssysValid) {
        out->ihRbCntl       = os + (ov.hasIhRbCntl ? ov.ihRbCntlOff : p->ihRbCntl);
        out->ihRbBase       = os + p->ihRbBase;
        out->ihRbBaseHi     = os + p->ihRbBaseHi;
        out->ihRbRptr       = os + p->ihRbRptr;
        out->ihRbWptr       = os + p->ihRbWptr;
        out->ihRbWptrAddrLo = os + p->ihRbWptrAddrLo;
        out->ihRbWptrAddrHi = os + p->ihRbWptrAddrHi;
        out->ihCntl         = os + p->ihCntl;
        out->ihDoorbellRptr = os + p->ihDoorbellRptr;
    }

    return kM6Ok;
}

static inline AMDGpuM6StatusCode amdgpuBuildGartVmCtx0Config(const AMDGpuVmCtx0Config &cfg,
                                                            AMDGpuVmCtx0Program *out) {
    if (!out) return kM6ErrInvalidArg;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));

    if (cfg.ptBasePhys == 0ULL || cfg.ptBasePhys > kM6MaxMcAddr) return kM6ErrOutOfBounds;
    if ((cfg.ptBasePhys & (kM6PageSizeBytes - 1ULL)) != 0ULL)   return kM6ErrUnaligned;

    if (cfg.apertureSize == 0ULL)                                 return kM6ErrInvalidArg;
    if ((cfg.apertureBase & (kM6PageSizeBytes - 1ULL)) != 0ULL ||
        (cfg.apertureSize & (kM6PageSizeBytes - 1ULL)) != 0ULL)   return kM6ErrUnaligned;
    if (cfg.apertureBase > kM6MaxMcAddr ||
        (cfg.apertureSize - 1ULL) > (kM6MaxMcAddr - cfg.apertureBase)) {
        return kM6ErrOutOfBounds;
    }

    const uint64_t endInclusive = cfg.apertureBase + (cfg.apertureSize - 1ULL);
    const uint64_t startPage    = cfg.apertureBase >> 12;
    const uint64_t endPage      = endInclusive >> 12;

    uint32_t ptFlags = kVmPteValidBit;
    if (cfg.systemRamPt) ptFlags |= kVmPteSystemBit;

    out->valid                = true;
    out->ptBasePhys           = cfg.ptBasePhys;
    out->apertureBase         = cfg.apertureBase;
    out->apertureEndInclusive = endInclusive;
    out->ptBaseLo             = static_cast<uint32_t>(cfg.ptBasePhys & 0xFFFFF000ULL) | ptFlags;
    out->ptBaseHi             = static_cast<uint32_t>((cfg.ptBasePhys >> 32) & 0x0000FFFFULL);
    out->startAddrLo          = static_cast<uint32_t>(startPage & 0xFFFFFFFFULL);
    out->startAddrHi          = static_cast<uint32_t>((startPage >> 32) & 0xFu);
    out->endAddrLo            = static_cast<uint32_t>(endPage & 0xFFFFFFFFULL);
    out->endAddrHi            = static_cast<uint32_t>((endPage >> 32) & 0xFu);
    out->cntlEnableVal        = (cfg.cntlOverride != 0u) ? cfg.cntlOverride : kVmCtx0CntlFlatGart;
    return kM6Ok;
}

static inline AMDGpuM6StatusCode amdgpuProgramVmCtx0(const AMDGpuMmioOps *ops,
                                                     const AMDGpuHwInitRegs *regs,
                                                     const AMDGpuVmCtx0Program *prog,
                                                     bool programMmhub,
                                                     bool dryRun,
                                                     AMDGpuM6StatusOut *statusOut) {
    if (!prog || !prog->valid) {
        if (statusOut) statusOut->lastVmStatus = kM6ErrInvalidArg;
        return kM6ErrInvalidArg;
    }

    if (statusOut) {
        statusOut->vmPtBasePhys           = prog->ptBasePhys;
        statusOut->vmApertureStart        = prog->apertureBase;
        statusOut->vmApertureEndInclusive = prog->apertureEndInclusive;
        statusOut->vmCtx0CntlStaged       = prog->cntlEnableVal;
        statusOut->vmInvalidatePolls      = 0u;
    }

    if (dryRun) {
        if (statusOut) {
            statusOut->m6Flags     |= kM6FlagVmDryRun;
            statusOut->m6Flags     &= ~kM6FlagVmLive;
            statusOut->lastVmStatus = kM6OkDryRun;
        }
        return kM6OkDryRun;
    }

    if (!ops || !ops->read32 || !ops->write32 || !regs || !regs->gcValid) {
        if (statusOut) statusOut->lastVmStatus = kM6ErrInvalidArg;
        return kM6ErrInvalidArg;
    }

    const uint32_t curCntl = ops->read32(ops->ctx, regs->gcVmCtx0Cntl);
    if (curCntl == 0xFFFFFFFFu) {
        if (statusOut) statusOut->lastVmStatus = kM6ErrDeadMmio;
        return kM6ErrDeadMmio;
    }

    // 1. Disable GC VM_CONTEXT0 while updating bounds and page-table base
    ops->write32(ops->ctx, regs->gcVmCtx0Cntl, curCntl & ~kVmCtx0CntlEnableBit);
    ops->write32(ops->ctx, regs->gcVmCtx0StartAddrLo, prog->startAddrLo);
    ops->write32(ops->ctx, regs->gcVmCtx0StartAddrHi, prog->startAddrHi);
    ops->write32(ops->ctx, regs->gcVmCtx0EndAddrLo, prog->endAddrLo);
    ops->write32(ops->ctx, regs->gcVmCtx0EndAddrHi, prog->endAddrHi);
    ops->write32(ops->ctx, regs->gcVmCtx0PtBaseLo, prog->ptBaseLo);
    ops->write32(ops->ctx, regs->gcVmCtx0PtBaseHi, prog->ptBaseHi);
    ops->write32(ops->ctx, regs->gcVmCtx0Cntl, prog->cntlEnableVal);

    const uint32_t rbLo   = ops->read32(ops->ctx, regs->gcVmCtx0PtBaseLo);
    const uint32_t rbHi   = ops->read32(ops->ctx, regs->gcVmCtx0PtBaseHi);
    const uint32_t rbCntl = ops->read32(ops->ctx, regs->gcVmCtx0Cntl);
    if (rbLo == 0xFFFFFFFFu || rbHi == 0xFFFFFFFFu || rbCntl == 0xFFFFFFFFu) {
        if (statusOut) statusOut->lastVmStatus = kM6ErrDeadMmio;
        return kM6ErrDeadMmio;
    }
    if (rbLo != prog->ptBaseLo || rbHi != prog->ptBaseHi ||
        (rbCntl & kVmCtx0CntlEnableBit) == 0u) {
        ops->write32(ops->ctx, regs->gcVmCtx0Cntl, curCntl & ~kVmCtx0CntlEnableBit);
        if (statusOut) statusOut->lastVmStatus = kM6ErrVerifyFailed;
        return kM6ErrVerifyFailed;
    }

    // 2. Optional MMHUB VM_CONTEXT0 mirroring for unified GART visibility
    bool mmhubDone = false;
    if (programMmhub && regs->mmhubValid) {
        const uint32_t mmCur = ops->read32(ops->ctx, regs->mmhubVmCtx0Cntl);
        if (mmCur == 0xFFFFFFFFu) {
            if (statusOut) statusOut->lastVmStatus = kM6ErrDeadMmio;
            return kM6ErrDeadMmio;
        }
        ops->write32(ops->ctx, regs->mmhubVmCtx0Cntl, mmCur & ~kVmCtx0CntlEnableBit);
        ops->write32(ops->ctx, regs->mmhubVmCtx0StartAddrLo, prog->startAddrLo);
        ops->write32(ops->ctx, regs->mmhubVmCtx0StartAddrHi, prog->startAddrHi);
        ops->write32(ops->ctx, regs->mmhubVmCtx0EndAddrLo, prog->endAddrLo);
        ops->write32(ops->ctx, regs->mmhubVmCtx0EndAddrHi, prog->endAddrHi);
        ops->write32(ops->ctx, regs->mmhubVmCtx0PtBaseLo, prog->ptBaseLo);
        ops->write32(ops->ctx, regs->mmhubVmCtx0PtBaseHi, prog->ptBaseHi);
        ops->write32(ops->ctx, regs->mmhubVmCtx0Cntl, prog->cntlEnableVal);

        if (ops->read32(ops->ctx, regs->mmhubVmCtx0PtBaseLo) != prog->ptBaseLo ||
            ops->read32(ops->ctx, regs->mmhubVmCtx0PtBaseHi) != prog->ptBaseHi) {
            ops->write32(ops->ctx, regs->mmhubVmCtx0Cntl, mmCur & ~kVmCtx0CntlEnableBit);
            if (statusOut) statusOut->lastVmStatus = kM6ErrVerifyFailed;
            return kM6ErrVerifyFailed;
        }
        mmhubDone = true;
    }

    // 3. Issue VMID 0 TLB invalidation and poll ACK
    ops->write32(ops->ctx, regs->gcVmInvEng0Req, kVmInvReqVmid0Flush);
    bool acked = false;
    uint32_t polls = 0u;
    for (uint32_t i = 0u; i < kM6VmInvPollMaxIters; ++i) {
        polls = i + 1u;
        const uint32_t ack = ops->read32(ops->ctx, regs->gcVmInvEng0Ack);
        if (ack == 0xFFFFFFFFu) {
            if (statusOut) {
                statusOut->vmInvalidatePolls = polls;
                statusOut->lastVmStatus      = kM6ErrDeadMmio;
            }
            return kM6ErrDeadMmio;
        }
        if ((ack & kVmInvAckVmid0Mask) != 0u) {
            acked = true;
            break;
        }
        if (ops->delayUs) ops->delayUs(ops->ctx, kM6VmInvPollDelayUs);
    }

    if (statusOut) {
        statusOut->vmInvalidatePolls = polls;
        statusOut->m6Flags          |= kM6FlagVmLive;
        statusOut->m6Flags          &= ~kM6FlagVmDryRun;
        if (mmhubDone) statusOut->m6Flags |= kM6FlagVmMmhubProgrammed;
        if (acked) statusOut->m6Flags |= kM6FlagVmInvalidated;
        statusOut->lastVmStatus = acked ? kM6Ok : kM6ErrTimeout;
    }
    return acked ? kM6Ok : kM6ErrTimeout;
}

static inline AMDGpuM6StatusCode amdgpuBuildCpRingConfig(const AMDGpuCpRingConfig &cfg,
                                                        AMDGpuCpRingProgram *out) {
    if (!out) return kM6ErrInvalidArg;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));

    if (!amdgpuIsPowerOfTwoU32(cfg.ringSizeBytes) ||
        cfg.ringSizeBytes < kM6MinCpRingBytes ||
        cfg.ringSizeBytes > kM6MaxCpRingBytes) {
        return kM6ErrInvalidArg;
    }
    if (cfg.ringGpuAddr == 0ULL || cfg.ringGpuAddr > kM6MaxMcAddr ||
        cfg.wbRptrGpuAddr == 0ULL || cfg.wbRptrGpuAddr > kM6MaxMcAddr) {
        return kM6ErrOutOfBounds;
    }
    if ((cfg.ringGpuAddr & (kM6PageSizeBytes - 1ULL)) != 0ULL) return kM6ErrUnaligned;
    if ((cfg.wbRptrGpuAddr & 0x7ULL) != 0ULL)                 return kM6ErrUnaligned;

    const uint32_t rbBufSz = amdgpuLog2Pow2U32(cfg.ringSizeBytes / 8u);
    const uint32_t rbBlkSz = (cfg.rbBlkSz != 0u) ? (cfg.rbBlkSz & 0x3Fu) : kCpDefaultRbBlkSz;

    uint32_t rbCntl = (rbBufSz & 0x3Fu) | (rbBlkSz << 8);
    if (cfg.noUpdate)            rbCntl |= kCpRbCntlNoUpdateBit;
    if (cfg.enableRptrWriteback) rbCntl |= kCpRbCntlRptrWrEnBit;

    const uint32_t dbByteOff = (cfg.doorbellDwordOffset << 2) & kCpRbDoorbellOffMask;

    out->valid              = true;
    out->ringGpuAddr        = cfg.ringGpuAddr;
    out->wbRptrGpuAddr      = cfg.wbRptrGpuAddr;
    out->ringSizeBytes      = cfg.ringSizeBytes;
    out->rb0Base            = static_cast<uint32_t>((cfg.ringGpuAddr >> 8) & 0xFFFFFFFFULL);
    out->rb0BaseHi          = static_cast<uint32_t>((cfg.ringGpuAddr >> 40) & 0x000000FFULL);
    out->rb0Cntl            = rbCntl;
    out->rptrAddrLo         = static_cast<uint32_t>(cfg.wbRptrGpuAddr & 0xFFFFFFFFULL);
    out->rptrAddrHi         = static_cast<uint32_t>((cfg.wbRptrGpuAddr >> 32) & 0xFFFFFFFFULL);
    out->doorbellCtrl       = dbByteOff | kCpRbDoorbellEnBit;
    out->doorbellRangeLower = dbByteOff;
    out->doorbellRangeUpper = dbByteOff + 4u; // Covers 64-bit doorbell dword pair
    return kM6Ok;
}

static inline AMDGpuM6StatusCode amdgpuInitCpGfx0Ring(const AMDGpuMmioOps *ops,
                                                     const AMDGpuHwInitRegs *regs,
                                                     const AMDGpuCpRingProgram *prog,
                                                     bool enableDoorbell,
                                                     bool dryRun,
                                                     AMDGpuM6StatusOut *statusOut) {
    if (!prog || !prog->valid) {
        if (statusOut) statusOut->lastCpStatus = kM6ErrInvalidArg;
        return kM6ErrInvalidArg;
    }

    if (statusOut) {
        statusOut->cpRingGpuAddr   = prog->ringGpuAddr;
        statusOut->cpRptrWbGpuAddr = prog->wbRptrGpuAddr;
        statusOut->cpRingSizeBytes = prog->ringSizeBytes;
        statusOut->cpRb0CntlStaged = prog->rb0Cntl;
    }

    if (dryRun) {
        if (statusOut) {
            statusOut->m6Flags     |= kM6FlagCpDryRun;
            statusOut->m6Flags     &= ~(kM6FlagCpLive | kM6FlagCpDoorbellArmed);
            statusOut->lastCpStatus = kM6OkDryRun;
        }
        return kM6OkDryRun;
    }

    if (!ops || !ops->read32 || !ops->write32 || !regs || !regs->gcValid) {
        if (statusOut) statusOut->lastCpStatus = kM6ErrInvalidArg;
        return kM6ErrInvalidArg;
    }

    const uint32_t curMeCntl = ops->read32(ops->ctx, regs->cpMeCntl);
    const uint32_t curRbCntl = ops->read32(ops->ctx, regs->cpRb0Cntl);
    if (curMeCntl == 0xFFFFFFFFu || curRbCntl == 0xFFFFFFFFu) {
        if (statusOut) statusOut->lastCpStatus = kM6ErrDeadMmio;
        return kM6ErrDeadMmio;
    }

    // 1. Halt CE/PFP/ME before reprogramming ring registers
    ops->write32(ops->ctx, regs->cpMeCntl, curMeCntl | regs->meHaltMask);

    ops->write32(ops->ctx, regs->cpRbVmId, 0u);
    ops->write32(ops->ctx, regs->cpRb0Base, prog->rb0Base);
    ops->write32(ops->ctx, regs->cpRb0BaseHi, prog->rb0BaseHi);
    ops->write32(ops->ctx, regs->cpRb0RptrAddr, prog->rptrAddrLo);
    ops->write32(ops->ctx, regs->cpRb0RptrAddrHi, prog->rptrAddrHi);
    ops->write32(ops->ctx, regs->cpRb0Wptr, 0u);
    ops->write32(ops->ctx, regs->cpRb0WptrHi, 0u);
    ops->write32(ops->ctx, regs->cpRb0Cntl, prog->rb0Cntl);

    if (enableDoorbell) {
        ops->write32(ops->ctx, regs->cpRb0DoorbellRangeLower, prog->doorbellRangeLower);
        ops->write32(ops->ctx, regs->cpRb0DoorbellRangeUpper, prog->doorbellRangeUpper);
        ops->write32(ops->ctx, regs->cpRb0DoorbellCtrl, prog->doorbellCtrl);
    }

    // 2. Verify base and control registers before unhalting CP
    const uint32_t rbBase   = ops->read32(ops->ctx, regs->cpRb0Base);
    const uint32_t rbBaseHi = ops->read32(ops->ctx, regs->cpRb0BaseHi);
    const uint32_t rbCntl   = ops->read32(ops->ctx, regs->cpRb0Cntl);
    if (rbBase == 0xFFFFFFFFu || rbBaseHi == 0xFFFFFFFFu || rbCntl == 0xFFFFFFFFu) {
        if (statusOut) statusOut->lastCpStatus = kM6ErrDeadMmio;
        return kM6ErrDeadMmio;
    }
    if (rbBase != prog->rb0Base || rbBaseHi != prog->rb0BaseHi || rbCntl != prog->rb0Cntl) {
        // Keep CP halted on mismatch
        if (statusOut) statusOut->lastCpStatus = kM6ErrVerifyFailed;
        return kM6ErrVerifyFailed;
    }

    // 3. Unhalt CE/PFP/ME once ring geometry is verified
    ops->write32(ops->ctx, regs->cpMeCntl, curMeCntl & ~regs->meHaltMask);

    if (statusOut) {
        statusOut->m6Flags     |= kM6FlagCpLive;
        statusOut->m6Flags     &= ~kM6FlagCpDryRun;
        if (enableDoorbell) statusOut->m6Flags |= kM6FlagCpDoorbellArmed;
        statusOut->lastCpStatus = kM6Ok;
    }
    return kM6Ok;
}

static inline AMDGpuM6StatusCode amdgpuBuildIhRingConfig(const AMDGpuIhRingConfig &cfg,
                                                        AMDGpuIhRingProgram *out) {
    if (!out) return kM6ErrInvalidArg;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));

    if (!amdgpuIsPowerOfTwoU32(cfg.ringSizeBytes) ||
        cfg.ringSizeBytes < kM6MinIhRingBytes ||
        cfg.ringSizeBytes > kM6MaxIhRingBytes) {
        return kM6ErrInvalidArg;
    }
    if (cfg.ivEntryBytes != 16u && cfg.ivEntryBytes != 32u) return kM6ErrInvalidArg;
    if (cfg.ihRingPhysAddr == 0ULL || cfg.ihRingPhysAddr > kM6MaxMcAddr ||
        cfg.ihWptrPhysAddr == 0ULL || cfg.ihWptrPhysAddr > kM6MaxMcAddr) {
        return kM6ErrOutOfBounds;
    }
    if ((cfg.ihRingPhysAddr & (kM6PageSizeBytes - 1ULL)) != 0ULL) return kM6ErrUnaligned;
    if ((cfg.ihWptrPhysAddr & 0x3ULL) != 0ULL)                    return kM6ErrUnaligned;

    const uint64_t ringAddr64 = cfg.ihRingPhysAddr;
    const uint64_t wptrAddr64 = cfg.ihWptrPhysAddr;
    const uint32_t rbSizeLog2 = amdgpuLog2Pow2U32(cfg.ringSizeBytes / 4u) & 0x1Fu;
    const uint32_t baseCntl   = (rbSizeLog2 << 1) | kIhRbCntlWptrWbEnBit;

    out->valid          = true;
    out->ihRingPhysAddr = ringAddr64;
    out->ihWptrPhysAddr = wptrAddr64;
    out->ringSizeBytes  = cfg.ringSizeBytes;
    out->ivEntryBytes   = cfg.ivEntryBytes;
    out->ihBase         = static_cast<uint32_t>((ringAddr64 >> 8) & 0xFFFFFFFFULL);
    out->ihBaseHi       = static_cast<uint32_t>((ringAddr64 >> 40) & 0x000000FFULL);
    out->wptrAddrLo     = static_cast<uint32_t>(wptrAddr64 & 0xFFFFFFFFULL);
    out->wptrAddrHi     = static_cast<uint32_t>((wptrAddr64 >> 32) & 0xFFFFFFFFULL);
    out->rbCntlDisabled = baseCntl;
    out->rbCntlEnabled  = baseCntl | kIhRbCntlEnableBit;
    out->ihCntlEnabled  = (cfg.cntlOverride != 0u) ? cfg.cntlOverride : kIhCntlIntrEnBit;
    return kM6Ok;
}

static inline AMDGpuM6StatusCode amdgpuInitIhRing(const AMDGpuMmioOps *ops,
                                                  const AMDGpuHwInitRegs *regs,
                                                  const AMDGpuIhRingProgram *prog,
                                                  bool dryRun,
                                                  AMDGpuM6StatusOut *statusOut) {
    if (!prog || !prog->valid) {
        if (statusOut) statusOut->lastIhStatus = kM6ErrInvalidArg;
        return kM6ErrInvalidArg;
    }

    if (statusOut) {
        statusOut->ihRbCntlStaged = prog->rbCntlEnabled;
    }

    if (dryRun) {
        if (statusOut) {
            statusOut->m6Flags     |= kM6FlagIhDryRun;
            statusOut->m6Flags     &= ~kM6FlagIhLive;
            statusOut->lastIhStatus = kM6OkDryRun;
        }
        return kM6OkDryRun;
    }

    if (!ops || !ops->read32 || !ops->write32 || !regs || !regs->osssysValid) {
        if (statusOut) statusOut->lastIhStatus = kM6ErrUnsupported;
        return kM6ErrUnsupported;
    }

    const uint32_t curCntl = ops->read32(ops->ctx, regs->ihRbCntl);
    if (curCntl == 0xFFFFFFFFu) {
        if (statusOut) statusOut->lastIhStatus = kM6ErrDeadMmio;
        return kM6ErrDeadMmio;
    }

    ops->write32(ops->ctx, regs->ihRbCntl, prog->rbCntlDisabled);
    ops->write32(ops->ctx, regs->ihRbBase, prog->ihBase);
    ops->write32(ops->ctx, regs->ihRbBaseHi, prog->ihBaseHi);
    ops->write32(ops->ctx, regs->ihRbWptrAddrLo, prog->wptrAddrLo);
    ops->write32(ops->ctx, regs->ihRbWptrAddrHi, prog->wptrAddrHi);
    ops->write32(ops->ctx, regs->ihRbRptr, 0u);
    ops->write32(ops->ctx, regs->ihRbWptr, 0u);
    ops->write32(ops->ctx, regs->ihRbCntl, prog->rbCntlEnabled);
    ops->write32(ops->ctx, regs->ihCntl, prog->ihCntlEnabled);

    const uint32_t rbBase   = ops->read32(ops->ctx, regs->ihRbBase);
    const uint32_t rbBaseHi = ops->read32(ops->ctx, regs->ihRbBaseHi);
    if (rbBase == 0xFFFFFFFFu || rbBaseHi == 0xFFFFFFFFu) {
        if (statusOut) statusOut->lastIhStatus = kM6ErrDeadMmio;
        return kM6ErrDeadMmio;
    }
    if (rbBase != prog->ihBase || rbBaseHi != prog->ihBaseHi) {
        ops->write32(ops->ctx, regs->ihRbCntl, prog->rbCntlDisabled);
        if (statusOut) statusOut->lastIhStatus = kM6ErrVerifyFailed;
        return kM6ErrVerifyFailed;
    }

    if (statusOut) {
        statusOut->m6Flags     |= kM6FlagIhLive;
        statusOut->m6Flags     &= ~kM6FlagIhDryRun;
        statusOut->lastIhStatus = kM6Ok;
    }
    return kM6Ok;
}

static inline uint32_t amdgpuIhPendingBytes(uint32_t wptrBytes,
                                            uint32_t rptrBytes,
                                            uint32_t ringSizeBytes,
                                            uint32_t ivEntryBytes) {
    if (!amdgpuIsPowerOfTwoU32(ringSizeBytes) ||
        (ivEntryBytes != 16u && ivEntryBytes != 32u)) {
        return 0u;
    }
    const uint32_t mask = ringSizeBytes - 1u;
    const uint32_t w    = wptrBytes & mask;
    const uint32_t r    = rptrBytes & mask;
    if ((w & (ivEntryBytes - 1u)) != 0u || (r & (ivEntryBytes - 1u)) != 0u) {
        return 0u;
    }
    return (w - r) & mask;
}

// Decodes a 16-byte (GFX9 IH v3/v4) or 32-byte (GFX10-12 IH v5/v6) interrupt vector entry.
static inline bool amdgpuDecodeIhEntry(const uint32_t *entry,
                                       uint32_t ivEntryBytes,
                                       AMDGpuIhDecodedIv *out) {
    if (!entry || !out || (ivEntryBytes != 16u && ivEntryBytes != 32u)) return false;
    amdgpu_ip_detail::zeroBytes(out, sizeof(*out));

    const uint32_t dw0 = entry[0];
    const uint32_t dw1 = entry[1];
    const uint32_t dw2 = entry[2];

    out->clientId  = static_cast<uint8_t>(dw0 & 0xFFu);
    out->srcId     = static_cast<uint8_t>((dw0 >> 8) & 0xFFu);
    out->ringId    = static_cast<uint8_t>((dw0 >> 16) & 0xFFu);
    out->vmId      = static_cast<uint8_t>((dw0 >> 24) & 0x0Fu);
    out->timestamp = (static_cast<uint64_t>(dw2 & 0xFFFFu) << 32) | static_cast<uint64_t>(dw1);
    out->pasId     = static_cast<uint16_t>((dw2 >> 16) & 0xFFFFu);

    if (ivEntryBytes == 32u) {
        out->srcData[0] = entry[4];
        out->srcData[1] = entry[5];
        out->srcData[2] = entry[6];
        out->srcData[3] = entry[7];
    } else {
        out->srcData[0] = entry[3];
    }
    return true;
}

static inline uint32_t amdgpuPackIhClientSrc(const AMDGpuIhDecodedIv &iv) {
    return (static_cast<uint32_t>(iv.vmId) << 24) |
           (static_cast<uint32_t>(iv.ringId) << 16) |
           (static_cast<uint32_t>(iv.srcId) << 8) |
           static_cast<uint32_t>(iv.clientId);
}

#endif // AMDGPU_HW_INIT_HPP