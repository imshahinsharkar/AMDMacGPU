// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../kext/Bringup/AMDGPUIPDiscovery.hpp"

static void putLe16(std::vector<uint8_t> &b, size_t off, uint16_t v) {
    b[off]     = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

static void putLe32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    b[off]     = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    b[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    b[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

static void putLe64(std::vector<uint8_t> &b, size_t off, uint64_t v) {
    putLe32(b, off, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    putLe32(b, off + 4, static_cast<uint32_t>(v >> 32));
}

static std::vector<uint8_t> buildSyntheticBlob(uint16_t tableVersion, bool base64) {
    const size_t tableOff = 64;
    const size_t dieOff   = tableOff + kIpDiscoveryHeaderSize; // 144
    const size_t stride   = base64 ? 8 : 4;
    const size_t ip0Size  = kIpEntryFixedSize + 2 * stride;    // GC (2 bases)
    const size_t ip1Size  = kIpEntryFixedSize + 1 * stride;    // DMU (1 base)
    const size_t totalLen = dieOff + kDieHeaderSize + ip0Size + ip1Size;

    std::vector<uint8_t> buf(totalLen, 0);

    // binary_header
    putLe32(buf, 0, kIpDiscoverySignature);
    putLe16(buf, 4, 1);
    putLe16(buf, 6, 0);
    putLe16(buf, 10, static_cast<uint16_t>(totalLen));

    // table_list[IP_DISCOVERY]
    const uint16_t tableSize = static_cast<uint16_t>(totalLen - tableOff);
    putLe16(buf, kBinTableListOffset + 0, static_cast<uint16_t>(tableOff));
    putLe16(buf, kBinTableListOffset + 4, tableSize);

    // ip_discovery_header
    putLe32(buf, tableOff + 0, kIpDiscoveryTableSignature);
    putLe16(buf, tableOff + 4, tableVersion);
    putLe16(buf, tableOff + 6, tableSize);
    putLe32(buf, tableOff + 8, 1);
    putLe16(buf, tableOff + 12, 1); // num_dies = 1
    putLe16(buf, tableOff + 14, 0); // die_info[0].die_id = 0
    putLe16(buf, tableOff + 16, static_cast<uint16_t>(dieOff));
    putLe16(buf, tableOff + 78, base64 ? 1 : 0);

    // die_header
    putLe16(buf, dieOff + 0, 0); // die_id = 0
    putLe16(buf, dieOff + 2, 2); // num_ips = 2

    // IP 0: GC v11.0.1 (sub_revision=2, variant=1)
    size_t cur = dieOff + kDieHeaderSize;
    putLe16(buf, cur + 0, 11); // GC_HWID
    buf[cur + 2] = 0;          // instance 0
    buf[cur + 3] = 2;          // 2 base addresses
    buf[cur + 4] = 11;
    buf[cur + 5] = 0;
    buf[cur + 6] = 1;
    buf[cur + 7] = static_cast<uint8_t>((1u << 4) | 2u);
    if (base64) {
        putLe64(buf, cur + 8, 0x0000000100001260ULL);
        putLe64(buf, cur + 16, 0x000000010000A000ULL);
    } else {
        putLe32(buf, cur + 8, 0x00001260u);
        putLe32(buf, cur + 12, 0x0000A000u);
    }
    cur += ip0Size;

    // IP 1: DMU v3.2.0
    putLe16(buf, cur + 0, 271); // DMU_HWID
    buf[cur + 2] = 0;
    buf[cur + 3] = 1;
    buf[cur + 4] = 3;
    buf[cur + 5] = 2;
    buf[cur + 6] = 0;
    buf[cur + 7] = 0;
    if (base64) {
        putLe64(buf, cur + 8, 0x0000000000000012ULL);
    } else {
        putLe32(buf, cur + 8, 0x00000012u);
    }

    // Compute table checksum first, then binary checksum
    const uint16_t tSum = amdgpuComputeChecksum16(buf.data() + tableOff, tableSize);
    putLe16(buf, kBinTableListOffset + 2, tSum);

    const uint16_t bSum = amdgpuComputeChecksum16(
        buf.data() + kBinChecksumStartOffset, totalLen - kBinChecksumStartOffset);
    putLe16(buf, 8, bSum);

    return buf;
}

int main() {
    // 1. v3 with 32-bit base addresses
    {
        auto blob = buildSyntheticBlob(3, false);
        AMDGpuIpDiscoveryResult res {};
        assert(amdgpuParseIpDiscovery(blob.data(), blob.size(), &res) == kIpParseOk);
        assert(res.binaryChecksumOk == 1 && res.tableChecksumOk == 1);
        assert(res.tableVersion == 3 && res.baseAddr64Bit == 0 && res.totalBlocks == 2);
        assert(res.blocks[0].hwId == 11 && res.blocks[0].major == 11 && res.blocks[0].revision == 1);
        assert(res.blocks[0].subRevision == 2 && res.blocks[0].variant == 1);
        assert(res.blocks[0].baseAddresses[0] == 0x1260ULL && res.blocks[0].baseAddresses[1] == 0xA000ULL);
        assert(res.blocks[1].hwId == 271 && res.blocks[1].baseAddresses[0] == 0x12ULL);
    }

    // 2. v4 with 64-bit base addresses
    {
        auto blob = buildSyntheticBlob(4, true);
        AMDGpuIpDiscoveryResult res {};
        assert(amdgpuParseIpDiscovery(blob.data(), blob.size(), &res) == kIpParseOk);
        assert(res.tableVersion == 4 && res.baseAddr64Bit == 1 && res.totalBlocks == 2);
        assert(res.blocks[0].baseAddresses[0] == 0x0000000100001260ULL);
        assert(res.blocks[0].baseAddresses[1] == 0x000000010000A000ULL);
    }

    // 3. Corrupted checksum must fail cleanly
    {
        auto blob = buildSyntheticBlob(3, false);
        blob.back() ^= 0xFF;
        AMDGpuIpDiscoveryResult res {};
        assert(amdgpuParseIpDiscovery(blob.data(), blob.size(), &res) == kIpParseBadBinChecksum);
    }

    std::printf("ip_discovery_test: all assertions passed.\n");
    return 0;
}
