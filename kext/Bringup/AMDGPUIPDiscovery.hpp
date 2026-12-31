// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_IP_DISCOVERY_HPP
#define AMDGPU_IP_DISCOVERY_HPP

#include <stddef.h>
#include <stdint.h>
#include "AMDGPUDeviceTable.hpp"

// Layout offsets matching Linux drivers/gpu/drm/amd/include/discovery.h
static constexpr size_t kBinHeaderSize            = 60; // 12 B header + 6 * 8 B table_info
static constexpr size_t kBinChecksumStartOffset   = 10; // byte offset of binary_size
static constexpr size_t kBinTableListOffset       = 12;
static constexpr size_t kBinTableEntrySize        = 8;  // offset, checksum, size, padding
static constexpr size_t kIpDiscoveryHeaderSize    = 80; // 14 B + 16 * 4 B die_info + 2 B flags
static constexpr size_t kIpDiscoveryMaxDies       = 16;
static constexpr size_t kDieHeaderSize            = 4;  // die_id, num_ips
static constexpr size_t kIpEntryFixedSize         = 8;  // hw_id..flagsByte

struct AMDGpuIpDiscoveryResult {
    uint32_t binarySignature;
    uint16_t binaryVersionMajor;
    uint16_t binaryVersionMinor;
    uint32_t binarySize;
    uint16_t tableVersion;
    uint16_t numDies;
    uint8_t  readMethod;
    uint8_t  binaryChecksumOk;
    uint8_t  tableChecksumOk;
    uint8_t  baseAddr64Bit;
    uint32_t totalBlocks;
    uint32_t truncatedBlocks;
    AMDGpuIpBlockOut blocks[kMaxStoredIpBlocks];
};

enum AMDGpuIpParseStatus : int32_t {
    kIpParseOk             = 0,
    kIpParseBufTooSmall    = -1,
    kIpParseBadBinMagic    = -2,
    kIpParseBadBinSize     = -3,
    kIpParseBadBinChecksum = -4,
    kIpParseBadTableBounds = -5,
    kIpParseBadTableMagic  = -6,
    kIpParseBadDieBounds   = -7,
    kIpParseBadIpBounds    = -8,
};

namespace amdgpu_ip_detail {

static inline uint16_t readLe16(const uint8_t *p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

static inline uint32_t readLe32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

static inline uint64_t readLe64(const uint8_t *p) {
    return static_cast<uint64_t>(readLe32(p)) |
           (static_cast<uint64_t>(readLe32(p + 4)) << 32);
}

static inline void zeroBytes(void *dst, size_t len) {
    auto *b = static_cast<uint8_t *>(dst);
    for (size_t i = 0; i < len; ++i) b[i] = 0;
}

} // namespace amdgpu_ip_detail

static inline uint16_t amdgpuComputeChecksum16(const uint8_t *data, size_t len) {
    uint16_t sum = 0;
    for (size_t i = 0; i < len; ++i) {
        sum = static_cast<uint16_t>(sum + data[i]);
    }
    return sum;
}

static inline AMDGpuIpParseStatus amdgpuParseIpDiscovery(const uint8_t *buf,
                                                         size_t bufLen,
                                                         AMDGpuIpDiscoveryResult *out) {
    using namespace amdgpu_ip_detail;

    if (!buf || !out || bufLen < kBinHeaderSize) {
        return kIpParseBufTooSmall;
    }

    zeroBytes(out, sizeof(*out));

    // 1. Parse binary_header
    out->binarySignature    = readLe32(buf + 0);
    out->binaryVersionMajor = readLe16(buf + 4);
    out->binaryVersionMinor = readLe16(buf + 6);
    const uint16_t binChecksum = readLe16(buf + 8);
    const uint16_t binSize     = readLe16(buf + 10);
    out->binarySize = binSize;

    if (out->binarySignature != kIpDiscoverySignature) {
        return kIpParseBadBinMagic;
    }
    if (binSize < kBinHeaderSize || binSize > bufLen) {
        return kIpParseBadBinSize;
    }

    const uint16_t calcBinChecksum =
        amdgpuComputeChecksum16(buf + kBinChecksumStartOffset, binSize - kBinChecksumStartOffset);
    out->binaryChecksumOk = (calcBinChecksum == binChecksum) ? 1 : 0;
    if (!out->binaryChecksumOk) {
        return kIpParseBadBinChecksum;
    }

    // 2. Locate table_list[IP_DISCOVERY] (index 0)
    const size_t tInfoOff       = kBinTableListOffset + 0 * kBinTableEntrySize;
    const uint16_t tableOffset  = readLe16(buf + tInfoOff + 0);
    const uint16_t tableCsum    = readLe16(buf + tInfoOff + 2);
    const uint16_t tableSize    = readLe16(buf + tInfoOff + 4);

    if (tableSize < kIpDiscoveryHeaderSize ||
        static_cast<size_t>(tableOffset) + static_cast<size_t>(tableSize) > binSize) {
        return kIpParseBadTableBounds;
    }

    const uint16_t calcTableCsum = amdgpuComputeChecksum16(buf + tableOffset, tableSize);
    out->tableChecksumOk = (tableCsum == 0 || calcTableCsum == tableCsum) ? 1 : 0;

    // 3. Parse ip_discovery_header
    const uint8_t *ihdr = buf + tableOffset;
    const uint32_t tableSig = readLe32(ihdr + 0);
    if (tableSig != kIpDiscoveryTableSignature) {
        return kIpParseBadTableMagic;
    }

    out->tableVersion = readLe16(ihdr + 4);
    out->numDies      = readLe16(ihdr + 12);
    if (out->numDies == 0 || out->numDies > kIpDiscoveryMaxDies) {
        return kIpParseBadDieBounds;
    }

    const uint16_t flagsWord = readLe16(ihdr + 78);
    out->baseAddr64Bit = (out->tableVersion >= 4 && (flagsWord & 0x0001u)) ? 1 : 0;
    const size_t addrStride = out->baseAddr64Bit ? 8 : 4;

    // 4. Walk each die and its IP entries
    for (uint16_t d = 0; d < out->numDies; ++d) {
        const size_t dieInfoOff  = 14 + static_cast<size_t>(d) * 4;
        const uint16_t dieOffset = readLe16(ihdr + dieInfoOff + 2);

        if (static_cast<size_t>(dieOffset) + kDieHeaderSize > binSize) {
            return kIpParseBadDieBounds;
        }

        const uint16_t dieId  = readLe16(buf + dieOffset + 0);
        const uint16_t numIps = readLe16(buf + dieOffset + 2);
        size_t cursor         = static_cast<size_t>(dieOffset) + kDieHeaderSize;

        for (uint16_t j = 0; j < numIps; ++j) {
            if (cursor + kIpEntryFixedSize > binSize) {
                return kIpParseBadIpBounds;
            }

            const uint8_t *ip      = buf + cursor;
            const uint16_t hwId    = readLe16(ip + 0);
            const uint8_t instNum  = ip[2];
            const uint8_t numBases = ip[3];
            const uint8_t major    = ip[4];
            const uint8_t minor    = ip[5];
            const uint8_t rev      = ip[6];
            const uint8_t flags    = ip[7];

            const size_t addrBytes = static_cast<size_t>(numBases) * addrStride;
            if (cursor + kIpEntryFixedSize + addrBytes > binSize) {
                return kIpParseBadIpBounds;
            }

            if (out->totalBlocks < kMaxStoredIpBlocks) {
                AMDGpuIpBlockOut &dst = out->blocks[out->totalBlocks++];
                dst.dieId          = dieId;
                dst.hwId           = hwId;
                dst.instanceNumber = instNum;
                dst.major          = major;
                dst.minor          = minor;
                dst.revision       = rev;

                if (out->tableVersion <= 2) {
                    dst.harvest     = flags & 0x0Fu;
                    dst.subRevision = 0;
                    dst.variant     = 0;
                } else {
                    dst.subRevision = flags & 0x0Fu;
                    dst.variant     = (flags >> 4) & 0x0Fu;
                    dst.harvest     = 0;
                }

                const uint8_t copyCount =
                    (numBases > kMaxIpBaseAddresses) ? static_cast<uint8_t>(kMaxIpBaseAddresses) : numBases;
                dst.numBaseAddress = copyCount;

                const uint8_t *addrPtr = ip + kIpEntryFixedSize;
                for (uint8_t b = 0; b < copyCount; ++b) {
                    dst.baseAddresses[b] = out->baseAddr64Bit
                        ? readLe64(addrPtr + static_cast<size_t>(b) * 8)
                        : static_cast<uint64_t>(readLe32(addrPtr + static_cast<size_t>(b) * 4));
                }
            } else {
                out->truncatedBlocks++;
            }

            cursor += kIpEntryFixedSize + addrBytes;
        }
    }

    return kIpParseOk;
}

#endif // AMDGPU_IP_DISCOVERY_HPP
