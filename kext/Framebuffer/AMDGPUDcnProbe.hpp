// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_DCN_PROBE_HPP
#define AMDGPU_DCN_PROBE_HPP

#include <stddef.h>
#include <stdint.h>

static constexpr uint32_t kMaxDisplayModes = 16u;
static constexpr uint32_t kMaxEdidBytes    = 256u; // Block 0 (128 B) + optional CEA-861 Block 1 (128 B)

enum AMDGpuDcnGen : uint32_t {
    kDcnGenUnknown = 0,
    kDcnGen2x      = 2,  // DCN 2.0 / 2.1 (Renoir / Cezanne / Barcelo / Navi 1x)
    kDcnGen30x     = 30, // DCN 3.0 (Navi 2x)
    kDcnGen31x     = 31, // DCN 3.1.x (Rembrandt / Phoenix / Hawk Point)
    kDcnGen32x     = 32, // DCN 3.2.x (Navi 31 / Navi 32 / Navi 33)
    kDcnGen40x     = 40, // DCN 4.0.x (Navi 48 / RDNA 4)
};

enum AMDGpuModeSource : uint8_t {
    kModeSourceGop         = 0,
    kModeSourceEdidDtd     = 1,
    kModeSourceEdidCeaDtd  = 2,
    kModeSourceEdidStd     = 3,
    kModeSourceEdidEst     = 4,
};

// DCN OTG0 & HUBP0 register dword offsets relative to IP Discovery DMU baseAddresses[0]
// (derived from Linux drivers/gpu/drm/amd/include/asic_reg/dcn/ headers).
// Note: otg0MasterUpdateLock, otg0BlankControl, and hubp0FlipControl are nominal baseline
// offsets that vary across steppings; verify against your target ASIC's dcn_*_offset.h
// (or override via amdgpu_fb_otg_lock_off / amdgpu_fb_flip_ctrl_off) before live writes.
struct AMDGpuDcnRegProfile {
    AMDGpuDcnGen gen;
    const char  *name;
    uint32_t     otg0Control;
    uint32_t     otg0HTotal;
    uint32_t     otg0HBlankStartEnd;
    uint32_t     otg0HSyncA;
    uint32_t     otg0VTotal;
    uint32_t     otg0VBlankStartEnd;
    uint32_t     otg0VSyncA;
    uint32_t     hubp0SurfAddrLow;
    uint32_t     hubp0SurfAddrHigh;
    uint32_t     hubp0SurfConfig;
    uint32_t     aux0ControlOffset;    // Relative to DMU segment 2 base
    uint32_t     auxStrideDwords;
    uint32_t     auxCount;
    uint32_t     otg0MasterUpdateLock; // M4C: OTG0_OTG_MASTER_UPDATE_LOCK (nominal)
    uint32_t     otg0BlankControl;     // M4C: OTG0_OTG_BLANK_CONTROL (nominal)
    uint32_t     hubp0FlipControl;     // M4C: HUBP0_DCSURF_FLIP_CONTROL (nominal)
};

static constexpr AMDGpuDcnRegProfile kDcnProfiles[] = {
    // DCN 2.0 / 2.1 (Vega APU Renoir/Cezanne/Barcelo, Navi 1x)
    {
        kDcnGen2x, "DCN 2.x",
        0x1B80u, 0x1B81u, 0x1B82u, 0x1B83u,
        0x1B86u, 0x1B87u, 0x1B88u,
        0x05F9u, 0x05FAu, 0x05E2u,
        0x1F50u, 0x001Cu, 4u,
        0x1BBCu, 0x1B8Eu, 0x0620u,
    },
    // DCN 3.0.x (Navi 2x)
    {
        kDcnGen30x, "DCN 3.0",
        0x1B80u, 0x1B81u, 0x1B82u, 0x1B83u,
        0x1B86u, 0x1B87u, 0x1B88u,
        0x05F9u, 0x05FAu, 0x05E2u,
        0x1F50u, 0x001Cu, 6u,
        0x1BBCu, 0x1B8Eu, 0x0620u,
    },
    // DCN 3.1.x (Rembrandt / Phoenix APUs)
    {
        kDcnGen31x, "DCN 3.1",
        0x1B80u, 0x1B81u, 0x1B82u, 0x1B83u,
        0x1B86u, 0x1B87u, 0x1B88u,
        0x05F9u, 0x05FAu, 0x05E2u,
        0x1F50u, 0x001Cu, 5u,
        0x1BBCu, 0x1B8Eu, 0x0620u,
    },
    // DCN 3.2.x (Navi 31 / Navi 32 / Navi 33)
    {
        kDcnGen32x, "DCN 3.2",
        0x2080u, 0x2081u, 0x2082u, 0x2083u,
        0x2086u, 0x2087u, 0x2088u,
        0x066Cu, 0x066Du, 0x0655u,
        0x1F50u, 0x001Cu, 5u,
        0x20BCu, 0x208Eu, 0x0693u,
    },
    // DCN 4.0.x (Navi 48 / RDNA 4)
    {
        kDcnGen40x, "DCN 4.0",
        0x2080u, 0x2081u, 0x2082u, 0x2083u,
        0x2086u, 0x2087u, 0x2088u,
        0x066Cu, 0x066Du, 0x0655u,
        0x1F50u, 0x001Cu, 5u,
        0x20BCu, 0x208Eu, 0x0693u,
    },
};

struct AMDGpuDmuInfo {
    bool     valid;
    uint8_t  major;
    uint8_t  minor;
    uint8_t  revision;
    uint8_t  reserved;
    uint32_t baseDword;
};

struct AMDGpuDcnTimingState {
    bool     probed;
    bool     timingValid;
    bool     otgMasterEnabled;
    uint32_t activeWidth;
    uint32_t activeHeight;
    uint32_t hTotal;
    uint32_t vTotal;
    uint32_t hBlankStart;
    uint32_t hBlankEnd;
    uint32_t vBlankStart;
    uint32_t vBlankEnd;
    uint32_t hSyncWidth;
    uint32_t vSyncWidth;
    uint64_t primarySurfaceGpuAddr;
    uint32_t rawOtgControl;
    uint32_t rawSurfConfig;
};

struct AMDGpuEdidSummary {
    bool     valid;
    uint8_t  edidVersion;
    uint8_t  edidRevision;
    uint8_t  extensionCount;
    uint8_t  reserved;
    uint16_t productCode;
    char     manufacturer[4]; // 3-letter PNP ID + NUL
    uint32_t prefWidth;
    uint32_t prefHeight;
    uint32_t prefHBlank;
    uint32_t prefVBlank;
    uint64_t prefPixelClockHz;
    uint32_t prefRefreshHz;
};

struct AMDGpuDisplayMode {
    uint32_t         modeId; // 1-based IODisplayModeID
    uint32_t         width;
    uint32_t         height;
    uint32_t         refreshHz;
    uint32_t         rowBytes;
    uint32_t         hBlank;
    uint32_t         vBlank;
    uint32_t         hSyncOffset;
    uint32_t         hSyncPulse;
    uint32_t         vSyncOffset;
    uint32_t         vSyncPulse;
    uint64_t         pixelClockHz;
    bool             hasDetailedTiming;
    bool             isSafeGopMode;
    bool             isPreferred;
    AMDGpuModeSource source;
};

struct AMDGpuModeTable {
    uint32_t          count;
    AMDGpuDisplayMode modes[kMaxDisplayModes];
};

namespace amdgpu_dcn_detail {

static inline bool parseDecUint(const char **p, uint32_t *out) {
    if (!p || !*p || !out) return false;
    const char *s = *p;
    if (*s < '0' || *s > '9') return false;
    uint32_t v = 0u;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + static_cast<uint32_t>(*s - '0');
        ++s;
    }
    *p   = s;
    *out = v;
    return true;
}

static inline bool parseHexUint64(const char **p, uint64_t *out) {
    if (!p || !*p || !out) return false;
    const char *s = *p;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    uint64_t v = 0ULL;
    size_t digits = 0;
    while (true) {
        char c = *s;
        uint64_t d = 0;
        if (c >= '0' && c <= '9') d = static_cast<uint64_t>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<uint64_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = static_cast<uint64_t>(c - 'A' + 10);
        else break;
        v = (v << 4) | d;
        ++digits;
        ++s;
    }
    if (digits == 0) return false;
    *p   = s;
    *out = v;
    return true;
}

static inline uint32_t alignPitch256(uint32_t width) {
    return (width * 4u + 255u) & ~255u;
}

static inline bool decodeEdidDtd(const uint8_t *dtd,
                                 AMDGpuModeSource source,
                                 bool isPreferred,
                                 AMDGpuDisplayMode *out) {
    if (!dtd || !out) return false;
    const uint16_t pixClk10k = static_cast<uint16_t>(static_cast<uint16_t>(dtd[0]) | (static_cast<uint16_t>(dtd[1]) << 8));
    if (pixClk10k == 0u) return false; // Display descriptor block, not a timing descriptor

    const uint32_t hActive     = static_cast<uint32_t>(dtd[2]) | ((static_cast<uint32_t>(dtd[4]) & 0xF0u) << 4);
    const uint32_t hBlank      = static_cast<uint32_t>(dtd[3]) | ((static_cast<uint32_t>(dtd[4]) & 0x0Fu) << 8);
    const uint32_t vActive     = static_cast<uint32_t>(dtd[5]) | ((static_cast<uint32_t>(dtd[7]) & 0xF0u) << 4);
    const uint32_t vBlank      = static_cast<uint32_t>(dtd[6]) | ((static_cast<uint32_t>(dtd[7]) & 0x0Fu) << 8);
    const uint32_t hSyncOffset = static_cast<uint32_t>(dtd[8]) | ((static_cast<uint32_t>(dtd[11]) & 0xC0u) << 2);
    const uint32_t hSyncPulse  = static_cast<uint32_t>(dtd[9]) | ((static_cast<uint32_t>(dtd[11]) & 0x30u) << 4);
    const uint32_t vSyncOffset = ((static_cast<uint32_t>(dtd[10]) >> 4) & 0x0Fu) |
                                 ((static_cast<uint32_t>(dtd[11]) & 0x0Cu) << 2);
    const uint32_t vSyncPulse  = (static_cast<uint32_t>(dtd[10]) & 0x0Fu) |
                                 ((static_cast<uint32_t>(dtd[11]) & 0x03u) << 4);

    if (hActive < 320u || hActive > 7680u || vActive < 200u || vActive > 4320u ||
        hBlank == 0u || vBlank == 0u) {
        return false;
    }

    const uint64_t pixelClockHz = static_cast<uint64_t>(pixClk10k) * 10000ULL;
    const uint64_t totalPixels =
        static_cast<uint64_t>(hActive + hBlank) * static_cast<uint64_t>(vActive + vBlank);
    if (totalPixels == 0ULL) return false;

    const uint32_t refreshHz = static_cast<uint32_t>((pixelClockHz + totalPixels / 2ULL) / totalPixels);
    if (refreshHz < 24u || refreshHz > 360u) return false;

    out->modeId            = 0u;
    out->width             = hActive;
    out->height            = vActive;
    out->refreshHz         = refreshHz;
    out->rowBytes          = alignPitch256(hActive);
    out->hBlank            = hBlank;
    out->vBlank            = vBlank;
    out->hSyncOffset       = hSyncOffset;
    out->hSyncPulse        = hSyncPulse;
    out->vSyncOffset       = vSyncOffset;
    out->vSyncPulse        = vSyncPulse;
    out->pixelClockHz      = pixelClockHz;
    out->hasDetailedTiming = true;
    out->isSafeGopMode     = false;
    out->isPreferred       = isPreferred;
    out->source            = source;
    return true;
}

static inline void addOrMergeMode(AMDGpuModeTable *table, const AMDGpuDisplayMode &cand) {
    if (!table) return;

    for (uint32_t i = 0; i < table->count; ++i) {
        AMDGpuDisplayMode &cur = table->modes[i];
        if (cur.width == cand.width && cur.height == cand.height && cur.refreshHz == cand.refreshHz) {
            if (!cur.hasDetailedTiming && cand.hasDetailedTiming) {
                cur.hBlank            = cand.hBlank;
                cur.vBlank            = cand.vBlank;
                cur.hSyncOffset       = cand.hSyncOffset;
                cur.hSyncPulse        = cand.hSyncPulse;
                cur.vSyncOffset       = cand.vSyncOffset;
                cur.vSyncPulse        = cand.vSyncPulse;
                cur.pixelClockHz      = cand.pixelClockHz;
                cur.hasDetailedTiming = true;
            }
            if (cand.isPreferred) cur.isPreferred = true;
            return;
        }
    }

    if (table->count >= kMaxDisplayModes) return;
    AMDGpuDisplayMode entry = cand;
    entry.modeId = table->count + 1u;
    table->modes[table->count++] = entry;
}

} // namespace amdgpu_dcn_detail

// Parses AMDGPUBringup's IORegistry "IP_DMU_0_0" string: "v<maj>.<min>.<rev> base0=0x<hex>"
static inline bool amdgpuParseDmuPropString(const char *str, AMDGpuDmuInfo *out) {
    if (!str || !out) return false;
    out->valid     = false;
    out->major     = 0;
    out->minor     = 0;
    out->revision  = 0;
    out->reserved  = 0;
    out->baseDword = 0;

    const char *p = str;
    if (*p != 'v' && *p != 'V') return false;
    ++p;

    uint32_t maj = 0, min = 0, rev = 0;
    if (!amdgpu_dcn_detail::parseDecUint(&p, &maj) || *p != '.') return false;
    ++p;
    if (!amdgpu_dcn_detail::parseDecUint(&p, &min) || *p != '.') return false;
    ++p;
    if (!amdgpu_dcn_detail::parseDecUint(&p, &rev)) return false;

    while (*p == ' ') ++p;
    const char prefix[] = "base0=";
    for (size_t i = 0; i < 6; ++i) {
        if (p[i] != prefix[i]) return false;
    }
    p += 6;

    uint64_t base0 = 0ULL;
    if (!amdgpu_dcn_detail::parseHexUint64(&p, &base0)) return false;

    out->valid     = true;
    out->major     = static_cast<uint8_t>(maj & 0xFFu);
    out->minor     = static_cast<uint8_t>(min & 0xFFu);
    out->revision  = static_cast<uint8_t>(rev & 0xFFu);
    out->baseDword = static_cast<uint32_t>(base0 & 0xFFFFFFFFULL);
    return true;
}

static inline const AMDGpuDcnRegProfile *amdgpuSelectDcnProfile(uint8_t dmuMajor, uint8_t dmuMinor) {
    AMDGpuDcnGen target = kDcnGenUnknown;
    if (dmuMajor == 2) {
        target = kDcnGen2x;
    } else if (dmuMajor == 3) {
        if (dmuMinor == 0) target = kDcnGen30x;
        else if (dmuMinor == 1) target = kDcnGen31x;
        else target = kDcnGen32x;
    } else if (dmuMajor >= 4) {
        target = kDcnGen40x;
    } else {
        return nullptr;
    }

    const size_t count = sizeof(kDcnProfiles) / sizeof(kDcnProfiles[0]);
    for (size_t i = 0; i < count; ++i) {
        if (kDcnProfiles[i].gen == target) return &kDcnProfiles[i];
    }
    return nullptr;
}

// Decodes raw read-only OTG0 / HUBP0 registers into active display geometry.
static inline void amdgpuDecodeDcnRegs(uint32_t otgControl,
                                       uint32_t otgHTotal,
                                       uint32_t otgHBlank,
                                       uint32_t otgHSyncA,
                                       uint32_t otgVTotal,
                                       uint32_t otgVBlank,
                                       uint32_t otgVSyncA,
                                       uint32_t surfAddrLo,
                                       uint32_t surfAddrHi,
                                       uint32_t surfConfig,
                                       AMDGpuDcnTimingState *out) {
    if (!out) return;
    out->probed                = true;
    out->timingValid           = false;
    out->rawOtgControl         = otgControl;
    out->rawSurfConfig         = surfConfig;
    out->otgMasterEnabled      = (otgControl != 0xFFFFFFFFu) && ((otgControl & 0x1u) != 0u);
    out->primarySurfaceGpuAddr =
        (surfAddrLo == 0xFFFFFFFFu && surfAddrHi == 0xFFFFFFFFu)
            ? 0ULL
            : (static_cast<uint64_t>(surfAddrHi & 0xFFFFu) << 32) | static_cast<uint64_t>(surfAddrLo);

    if (otgHTotal == 0xFFFFFFFFu || otgHBlank == 0xFFFFFFFFu ||
        otgVTotal == 0xFFFFFFFFu || otgVBlank == 0xFFFFFFFFu) {
        return;
    }

    out->hTotal      = (otgHTotal & 0x3FFFu) + 1u;
    out->vTotal      = (otgVTotal & 0x3FFFu) + 1u;
    out->hBlankStart = (otgHBlank & 0x3FFFu);
    out->hBlankEnd   = (otgHBlank >> 16) & 0x3FFFu;
    out->vBlankStart = (otgVBlank & 0x3FFFu);
    out->vBlankEnd   = (otgVBlank >> 16) & 0x3FFFu;

    const uint32_t hSyncStart = (otgHSyncA & 0x3FFFu);
    const uint32_t hSyncEnd   = (otgHSyncA >> 16) & 0x3FFFu;
    const uint32_t vSyncStart = (otgVSyncA & 0x3FFFu);
    const uint32_t vSyncEnd   = (otgVSyncA >> 16) & 0x3FFFu;

    out->hSyncWidth = (hSyncEnd > hSyncStart) ? (hSyncEnd - hSyncStart) : 0u;
    out->vSyncWidth = (vSyncEnd > vSyncStart) ? (vSyncEnd - vSyncStart) : 0u;

    if (out->hBlankStart > out->hBlankEnd && out->vBlankStart > out->vBlankEnd) {
        out->activeWidth  = out->hBlankStart - out->hBlankEnd;
        out->activeHeight = out->vBlankStart - out->vBlankEnd;
    } else {
        out->activeWidth  = 0u;
        out->activeHeight = 0u;
    }

    const bool plausible =
        out->activeWidth >= 320u && out->activeWidth <= 7680u &&
        out->activeHeight >= 200u && out->activeHeight <= 4320u &&
        out->hTotal > out->activeWidth && out->hTotal <= 16384u &&
        out->vTotal > out->activeHeight && out->vTotal <= 8192u;

    out->timingValid = plausible;
}

static inline bool amdgpuValidateEdidChecksum(const uint8_t *block128) {
    if (!block128) return false;
    uint8_t sum = 0u;
    for (size_t i = 0; i < 128u; ++i) {
        sum = static_cast<uint8_t>(sum + block128[i]);
    }
    return sum == 0u;
}

// Validates a 128-byte EDID 1.3/1.4 Block 0 and decodes the preferred Detailed Timing Descriptor.
static inline bool amdgpuParseEdidBlock0(const uint8_t *edid, size_t len, AMDGpuEdidSummary *out) {
    if (!edid || !out || len < 128u) return false;
    out->valid            = false;
    out->edidVersion      = 0;
    out->edidRevision     = 0;
    out->extensionCount   = 0;
    out->reserved         = 0;
    out->productCode      = 0;
    out->manufacturer[0]  = '\0';
    out->prefWidth        = 0;
    out->prefHeight       = 0;
    out->prefHBlank       = 0;
    out->prefVBlank       = 0;
    out->prefPixelClockHz = 0ULL;
    out->prefRefreshHz    = 0;

    static constexpr uint8_t kHeader[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    for (size_t i = 0; i < 8u; ++i) {
        if (edid[i] != kHeader[i]) return false;
    }
    if (!amdgpuValidateEdidChecksum(edid)) return false;

    const uint16_t mfg = static_cast<uint16_t>((static_cast<uint16_t>(edid[8]) << 8) | static_cast<uint16_t>(edid[9]));
    out->manufacturer[0] = static_cast<char>('@' + ((mfg >> 10) & 0x1Fu));
    out->manufacturer[1] = static_cast<char>('@' + ((mfg >> 5) & 0x1Fu));
    out->manufacturer[2] = static_cast<char>('@' + (mfg & 0x1Fu));
    out->manufacturer[3] = '\0';

    out->productCode    = static_cast<uint16_t>(static_cast<uint16_t>(edid[10]) | (static_cast<uint16_t>(edid[11]) << 8));
    out->edidVersion    = edid[18];
    out->edidRevision   = edid[19];
    out->extensionCount = edid[126];

    AMDGpuDisplayMode pref {};
    if (amdgpu_dcn_detail::decodeEdidDtd(edid + 54, kModeSourceEdidDtd, true, &pref)) {
        out->prefPixelClockHz = pref.pixelClockHz;
        out->prefWidth        = pref.width;
        out->prefHeight       = pref.height;
        out->prefHBlank       = pref.hBlank;
        out->prefVBlank       = pref.vBlank;
        out->prefRefreshHz    = pref.refreshHz;
    }

    out->valid = true;
    return true;
}

// Builds a deduplicated multi-mode table anchored by Mode ID 1 (active UEFI GOP scanout).
static inline void amdgpuBuildModeTable(uint32_t gopWidth,
                                        uint32_t gopHeight,
                                        uint32_t gopRowBytes,
                                        uint32_t gopRefreshHz,
                                        const AMDGpuDcnTimingState *dcnState,
                                        const uint8_t *edid,
                                        size_t edidLen,
                                        AMDGpuModeTable *out) {
    if (!out) return;
    out->count = 0u;

    AMDGpuDisplayMode gopMode {};
    gopMode.modeId        = 1u;
    gopMode.width         = gopWidth;
    gopMode.height        = gopHeight;
    gopMode.refreshHz     = (gopRefreshHz > 0u) ? gopRefreshHz : 60u;
    gopMode.rowBytes      = (gopRowBytes > 0u) ? gopRowBytes : amdgpu_dcn_detail::alignPitch256(gopWidth);
    gopMode.isSafeGopMode = true;
    gopMode.isPreferred   = false;
    gopMode.source        = kModeSourceGop;

    if (dcnState && dcnState->timingValid &&
        dcnState->activeWidth == gopWidth && dcnState->activeHeight == gopHeight) {
        gopMode.hBlank            = dcnState->hTotal - dcnState->activeWidth;
        gopMode.vBlank            = dcnState->vTotal - dcnState->activeHeight;
        gopMode.hSyncPulse        = dcnState->hSyncWidth;
        gopMode.vSyncPulse        = dcnState->vSyncWidth;
        gopMode.pixelClockHz      = static_cast<uint64_t>(dcnState->hTotal) *
                                    static_cast<uint64_t>(dcnState->vTotal) *
                                    static_cast<uint64_t>(gopMode.refreshHz);
        gopMode.hasDetailedTiming = true;
    }
    out->modes[out->count++] = gopMode;

    AMDGpuEdidSummary summary {};
    if (!edid || edidLen < 128u || !amdgpuParseEdidBlock0(edid, edidLen, &summary)) {
        return;
    }

    for (size_t i = 0; i < 4u; ++i) {
        AMDGpuDisplayMode dtdMode {};
        if (amdgpu_dcn_detail::decodeEdidDtd(edid + 54u + i * 18u, kModeSourceEdidDtd, i == 0u, &dtdMode)) {
            amdgpu_dcn_detail::addOrMergeMode(out, dtdMode);
        }
    }

    if (edidLen >= 256u && edid[128] == 0x02u && amdgpuValidateEdidChecksum(edid + 128u)) {
        const uint8_t dtdStart = edid[130];
        if (dtdStart >= 4u && dtdStart <= 127u) {
            for (size_t off = dtdStart; off + 18u <= 127u; off += 18u) {
                AMDGpuDisplayMode ceaMode {};
                if (amdgpu_dcn_detail::decodeEdidDtd(edid + 128u + off, kModeSourceEdidCeaDtd, false, &ceaMode)) {
                    amdgpu_dcn_detail::addOrMergeMode(out, ceaMode);
                }
            }
        }
    }

    for (size_t i = 0; i < 8u; ++i) {
        const uint8_t b0 = edid[38u + i * 2u];
        const uint8_t b1 = edid[39u + i * 2u];
        if ((b0 == 0x01u && b1 == 0x01u) || (b0 == 0x00u && b1 == 0x00u)) continue;

        const uint32_t w = (static_cast<uint32_t>(b0) + 31u) * 8u;
        const uint32_t aspect = (b1 >> 6) & 0x03u;
        const uint32_t hz = (static_cast<uint32_t>(b1) & 0x3Fu) + 60u;
        uint32_t h = 0u;
        switch (aspect) {
            case 0u: h = (summary.edidRevision >= 3u) ? (w * 10u) / 16u : w; break;
            case 1u: h = (w * 3u) / 4u; break;
            case 2u: h = (w * 4u) / 5u; break;
            case 3u: h = (w * 9u) / 16u; break;
            default: break;
        }
        if (w < 640u || w > 7680u || h < 480u || h > 4320u) continue;

        AMDGpuDisplayMode stdMode {};
        stdMode.width     = w;
        stdMode.height    = h;
        stdMode.refreshHz = hz;
        stdMode.rowBytes  = amdgpu_dcn_detail::alignPitch256(w);
        stdMode.source    = kModeSourceEdidStd;
        amdgpu_dcn_detail::addOrMergeMode(out, stdMode);
    }

    struct EstEntry { uint8_t byteIdx; uint8_t mask; uint32_t w; uint32_t h; uint32_t hz; };
    static constexpr EstEntry kEstModes[] = {
        { 36u, 0x08u, 1024u, 768u, 60u },
        { 35u, 0x01u,  800u, 600u, 60u },
        { 35u, 0x20u,  640u, 480u, 60u },
    };
    for (size_t i = 0; i < sizeof(kEstModes) / sizeof(kEstModes[0]); ++i) {
        if ((edid[kEstModes[i].byteIdx] & kEstModes[i].mask) != 0u) {
            AMDGpuDisplayMode estMode {};
            estMode.width     = kEstModes[i].w;
            estMode.height    = kEstModes[i].h;
            estMode.refreshHz = kEstModes[i].hz;
            estMode.rowBytes  = amdgpu_dcn_detail::alignPitch256(estMode.width);
            estMode.source    = kModeSourceEdidEst;
            amdgpu_dcn_detail::addOrMergeMode(out, estMode);
        }
    }
}

#endif // AMDGPU_DCN_PROBE_HPP