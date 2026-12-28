// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <cassert>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "../kext/Bringup/AMDGPUHwInit.hpp"

struct MockWrite {
    uint32_t reg;
    uint32_t val;
};

struct MockGpuMmio {
    bool deadMmio            = false;
    bool ignoreVmPtWrites    = false;
    bool ignoreCpBaseWrites  = false;
    bool forceInvTimeout     = false;
    uint32_t invPollsToAck   = 0u;
    uint32_t invAckReg       = 0u;
    uint32_t invReqReg       = 0u;
    uint32_t vmPtLoReg       = 0u;
    uint32_t cpRb0BaseReg    = 0u;
    uint32_t invPendingLeft  = 0u;

    std::unordered_map<uint32_t, uint32_t> regs;
    std::vector<MockWrite> writes;
    uint32_t delayCalls = 0u;

    static uint32_t sRead32(void *ctx, uint32_t reg) {
        auto *m = static_cast<MockGpuMmio *>(ctx);
        if (m->deadMmio) return 0xFFFFFFFFu;
        if (reg == m->invAckReg) {
            if (m->forceInvTimeout) return 0u;
            if (m->invPendingLeft > 0u) {
                --m->invPendingLeft;
                return 0u;
            }
            return kVmInvAckVmid0Mask;
        }
        auto it = m->regs.find(reg);
        return (it != m->regs.end()) ? it->second : 0u;
    }

    static void sWrite32(void *ctx, uint32_t reg, uint32_t val) {
        auto *m = static_cast<MockGpuMmio *>(ctx);
        if (m->deadMmio) return;
        m->writes.push_back({ reg, val });
        if (m->ignoreVmPtWrites && reg == m->vmPtLoReg) return;
        if (m->ignoreCpBaseWrites && reg == m->cpRb0BaseReg) return;
        if (reg == m->invReqReg) {
            m->invPendingLeft = m->invPollsToAck;
        }
        m->regs[reg] = val;
    }

    static void sDelayUs(void *ctx, uint32_t) {
        auto *m = static_cast<MockGpuMmio *>(ctx);
        ++m->delayCalls;
    }
};

static AMDGpuIpDiscoveryResult makeIpTable(uint8_t gcMaj, uint8_t gcMin, bool withMmhub, bool withOsssys) {
    AMDGpuIpDiscoveryResult ip {};
    uint32_t idx = 0u;
    ip.blocks[idx++] = { 0, 11u, 0, gcMaj, gcMin, 1, 0, 0, 0, 1, 0,
                         { 0x00001260ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL } }; // GC
    if (withMmhub) {
        ip.blocks[idx++] = { 0, 34u, 0, 3, 0, 0, 0, 0, 0, 1, 0,
                             { 0x0001A000ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL } }; // MMHUB
    }
    if (withOsssys) {
        ip.blocks[idx++] = { 0, 40u, 0, 6, 0, 0, 0, 0, 0, 1, 0,
                             { 0x000010A0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL } }; // OSSSYS
    }
    ip.totalBlocks = idx;
    return ip;
}

int main() {
    // 1. IP Discovery GC/MMHUB/OSSSYS resolution, profile selection & overrides
    {
        AMDGpuIpDiscoveryResult ip11 = makeIpTable(11, 0, true, true);
        AMDGpuHwInitOverrides ov {};
        AMDGpuHwInitRegs regs {};
        const AMDGpuHwInitProfile *prof = nullptr;

        assert(amdgpuResolveHwInitRegs(&ip11, ov, &regs, &prof) == kM6Ok);
        assert(prof && prof->gen == kGfxGen11 && prof->ivEntryBytes == 32u);
        assert(regs.gcValid && regs.mmhubValid && regs.osssysValid);
        assert(regs.gcBaseDword == 0x1260u);
        assert(regs.mmhubBaseDword == 0x1A000u);
        assert(regs.osssysBaseDword == 0x10A0u);

        ov.hasGcVmCntl = true;
        ov.gcVmCntlOff = 0x5555u;
        assert(amdgpuResolveHwInitRegs(&ip11, ov, &regs, &prof) == kM6Ok);
        assert(regs.gcVmCtx0Cntl == 0x1260u + 0x5555u);

        AMDGpuIpDiscoveryResult ip9 = makeIpTable(9, 3, false, true);
        assert(amdgpuResolveHwInitRegs(&ip9, {}, &regs, &prof) == kM6Ok);
        assert(prof && prof->gen == kGfxGen9 && prof->ivEntryBytes == 16u && !regs.mmhubValid);

        AMDGpuIpDiscoveryResult ip10 = makeIpTable(10, 3, true, true);
        assert(amdgpuResolveHwInitRegs(&ip10, {}, &regs, &prof) == kM6Ok);
        assert(prof && prof->gen == kGfxGen10);

        AMDGpuIpDiscoveryResult ip12 = makeIpTable(12, 0, true, true);
        assert(amdgpuResolveHwInitRegs(&ip12, {}, &regs, &prof) == kM6Ok);
        assert(prof && prof->gen == kGfxGen12);

        AMDGpuIpDiscoveryResult ipBad = makeIpTable(8, 0, false, false);
        assert(amdgpuResolveHwInitRegs(&ipBad, {}, &regs, &prof) == kM6ErrUnsupported);
    }

    // 2. VM_CONTEXT0 GART page-table encoding, dry-run, live write order, MMHUB & fault paths
    {
        AMDGpuIpDiscoveryResult ip = makeIpTable(11, 0, true, true);
        AMDGpuHwInitRegs regs {};
        assert(amdgpuResolveHwInitRegs(&ip, {}, &regs, nullptr) == kM6Ok);

        AMDGpuVmCtx0Config cfg {};
        cfg.ptBasePhys   = 0x0000000120000000ULL;
        cfg.apertureBase = 0x0000000400000000ULL;
        cfg.apertureSize = 128ULL * 1024ULL * 1024ULL;
        cfg.systemRamPt  = true;

        AMDGpuVmCtx0Program prog {};
        assert(amdgpuBuildGartVmCtx0Config(cfg, &prog) == kM6Ok);
        assert(prog.ptBaseLo == (0x20000000u | kVmPteValidBit | kVmPteSystemBit));
        assert(prog.ptBaseHi == 0x00000001u);
        assert(prog.startAddrLo == 0x00400000u && prog.startAddrHi == 0u);
        assert(prog.endAddrLo == 0x00407FFFu && prog.endAddrHi == 0u);

        AMDGpuVmCtx0Config bad = cfg;
        bad.ptBasePhys = 0x0000000120000100ULL;
        assert(amdgpuBuildGartVmCtx0Config(bad, &prog) == kM6ErrUnaligned);
        bad = cfg;
        bad.apertureSize = 0ULL;
        assert(amdgpuBuildGartVmCtx0Config(bad, &prog) == kM6ErrInvalidArg);
        bad = cfg;
        bad.apertureBase = 0x0000FFFFFFFFFF00ULL;
        assert(amdgpuBuildGartVmCtx0Config(bad, &prog) == kM6ErrUnaligned);
        bad = cfg;
        bad.apertureBase = 0x0001000000000000ULL;
        assert(amdgpuBuildGartVmCtx0Config(bad, &prog) == kM6ErrOutOfBounds);

        assert(amdgpuBuildGartVmCtx0Config(cfg, &prog) == kM6Ok);

        MockGpuMmio mock {};
        mock.invAckReg = regs.gcVmInvEng0Ack;
        mock.invReqReg = regs.gcVmInvEng0Req;
        mock.vmPtLoReg = regs.gcVmCtx0PtBaseLo;
        mock.regs[regs.gcVmCtx0Cntl] = 0x100u;
        AMDGpuMmioOps ops { &mock, MockGpuMmio::sRead32, MockGpuMmio::sWrite32, MockGpuMmio::sDelayUs };

        AMDGpuM6StatusOut st {};
        amdgpuResetM6Status(&st);

        assert(amdgpuProgramVmCtx0(&ops, &regs, &prog, false, true, &st) == kM6OkDryRun);
        assert(mock.writes.empty() && (st.m6Flags & kM6FlagVmDryRun) != 0u);

        mock.invPollsToAck = 2u;
        assert(amdgpuProgramVmCtx0(&ops, &regs, &prog, false, false, &st) == kM6Ok);
        assert(mock.writes.size() == 9u);
        assert(mock.writes[0].reg == regs.gcVmCtx0Cntl && (mock.writes[0].val & kVmCtx0CntlEnableBit) == 0u);
        assert(mock.writes[5].reg == regs.gcVmCtx0PtBaseLo && mock.writes[5].val == prog.ptBaseLo);
        assert(mock.writes[6].reg == regs.gcVmCtx0PtBaseHi && mock.writes[6].val == prog.ptBaseHi);
        assert(mock.writes[7].reg == regs.gcVmCtx0Cntl && (mock.writes[7].val & kVmCtx0CntlEnableBit) != 0u);
        assert(mock.writes[8].reg == regs.gcVmInvEng0Req && mock.writes[8].val == kVmInvReqVmid0Flush);
        assert(st.vmInvalidatePolls == 3u && mock.delayCalls == 2u);
        assert((st.m6Flags & (kM6FlagVmLive | kM6FlagVmInvalidated)) == (kM6FlagVmLive | kM6FlagVmInvalidated));

        mock.writes.clear();
        mock.invPollsToAck = 0u;
        assert(amdgpuProgramVmCtx0(&ops, &regs, &prog, true, false, &st) == kM6Ok);
        assert((st.m6Flags & kM6FlagVmMmhubProgrammed) != 0u);
        assert(mock.regs[regs.mmhubVmCtx0PtBaseLo] == prog.ptBaseLo);

        mock.writes.clear();
        mock.ignoreVmPtWrites = true;
        mock.regs[regs.gcVmCtx0PtBaseLo] = 0u;
        assert(amdgpuProgramVmCtx0(&ops, &regs, &prog, false, false, &st) == kM6ErrVerifyFailed);
        assert((mock.regs[regs.gcVmCtx0Cntl] & kVmCtx0CntlEnableBit) == 0u);

        mock.ignoreVmPtWrites = false;
        mock.forceInvTimeout  = true;
        assert(amdgpuProgramVmCtx0(&ops, &regs, &prog, false, false, &st) == kM6ErrTimeout);
        assert(st.vmInvalidatePolls == kM6VmInvPollMaxIters);

        mock.writes.clear();
        mock.deadMmio = true;
        assert(amdgpuProgramVmCtx0(&ops, &regs, &prog, false, false, &st) == kM6ErrDeadMmio);
        assert(mock.writes.empty());
    }

    // 3. CP/GFX0 ring initialization: dry-run, live w/ and w/o doorbell, halt on verify error
    {
        AMDGpuIpDiscoveryResult ip = makeIpTable(11, 0, true, true);
        AMDGpuHwInitRegs regs {};
        assert(amdgpuResolveHwInitRegs(&ip, {}, &regs, nullptr) == kM6Ok);

        AMDGpuCpRingConfig cfg {};
        cfg.ringGpuAddr         = 0x0000000400000000ULL;
        cfg.wbRptrGpuAddr       = 0x0000000400010000ULL;
        cfg.ringSizeBytes       = 65536u;
        cfg.doorbellDwordOffset = 0x0060u;
        cfg.enableRptrWriteback = true;

        AMDGpuCpRingProgram prog {};
        assert(amdgpuBuildCpRingConfig(cfg, &prog) == kM6Ok);
        assert(prog.rb0Base == 0x04000000u && prog.rb0BaseHi == 0u);
        assert((prog.rb0Cntl & 0x3Fu) == 13u);
        assert(prog.rptrAddrLo == 0x00010000u && prog.rptrAddrHi == 0x4u);
        assert(prog.doorbellRangeLower == 0x180u && prog.doorbellRangeUpper == 0x184u);
        assert(prog.doorbellCtrl == (0x180u | kCpRbDoorbellEnBit));

        AMDGpuCpRingConfig bad = cfg;
        bad.ringSizeBytes = 2048u;
        assert(amdgpuBuildCpRingConfig(bad, &prog) == kM6ErrInvalidArg);
        bad = cfg;
        bad.ringSizeBytes = 49152u;
        assert(amdgpuBuildCpRingConfig(bad, &prog) == kM6ErrInvalidArg);
        bad = cfg;
        bad.ringGpuAddr = 0x0000000400000100ULL;
        assert(amdgpuBuildCpRingConfig(bad, &prog) == kM6ErrUnaligned);
        bad = cfg;
        bad.wbRptrGpuAddr = 0x0000000400010004ULL;
        assert(amdgpuBuildCpRingConfig(bad, &prog) == kM6ErrUnaligned);

        assert(amdgpuBuildCpRingConfig(cfg, &prog) == kM6Ok);

        MockGpuMmio mock {};
        mock.cpRb0BaseReg = regs.cpRb0Base;
        AMDGpuMmioOps ops { &mock, MockGpuMmio::sRead32, MockGpuMmio::sWrite32, MockGpuMmio::sDelayUs };
        AMDGpuM6StatusOut st {};
        amdgpuResetM6Status(&st);

        assert(amdgpuInitCpGfx0Ring(&ops, &regs, &prog, false, true, &st) == kM6OkDryRun);
        assert(mock.writes.empty() && (st.m6Flags & kM6FlagCpDryRun) != 0u);

        assert(amdgpuInitCpGfx0Ring(&ops, &regs, &prog, false, false, &st) == kM6Ok);
        assert(mock.writes.size() == 10u);
        assert(mock.writes[0].reg == regs.cpMeCntl && (mock.writes[0].val & kCpMeHaltMask) == kCpMeHaltMask);
        assert(mock.writes[9].reg == regs.cpMeCntl && (mock.writes[9].val & kCpMeHaltMask) == 0u);
        assert((st.m6Flags & kM6FlagCpLive) != 0u && (st.m6Flags & kM6FlagCpDoorbellArmed) == 0u);

        mock.writes.clear();
        assert(amdgpuInitCpGfx0Ring(&ops, &regs, &prog, true, false, &st) == kM6Ok);
        assert(mock.writes.size() == 13u);
        assert(mock.writes[9].reg == regs.cpRb0DoorbellRangeLower && mock.writes[9].val == 0x180u);
        assert(mock.writes[11].reg == regs.cpRb0DoorbellCtrl && mock.writes[11].val == prog.doorbellCtrl);
        assert((st.m6Flags & kM6FlagCpDoorbellArmed) != 0u);

        mock.writes.clear();
        mock.ignoreCpBaseWrites = true;
        mock.regs[regs.cpRb0Base] = 0u;
        assert(amdgpuInitCpGfx0Ring(&ops, &regs, &prog, false, false, &st) == kM6ErrVerifyFailed);
        assert((mock.regs[regs.cpMeCntl] & kCpMeHaltMask) == kCpMeHaltMask);

        mock.writes.clear();
        mock.deadMmio = true;
        assert(amdgpuInitCpGfx0Ring(&ops, &regs, &prog, true, false, &st) == kM6ErrDeadMmio);
        assert(mock.writes.empty());
    }

    // 4. IH ring config, live init, wrap-around pending calc & 16B/32B IV decoding
    {
        AMDGpuIpDiscoveryResult ip = makeIpTable(11, 0, true, true);
        AMDGpuHwInitRegs regs {};
        assert(amdgpuResolveHwInitRegs(&ip, {}, &regs, nullptr) == kM6Ok);

        AMDGpuIhRingConfig cfg {};
        cfg.ihRingPhysAddr = 0x0000000120200000ULL;
        cfg.ihWptrPhysAddr = 0x0000000120210000ULL;
        cfg.ringSizeBytes  = 65536u;
        cfg.ivEntryBytes   = 32u;

        AMDGpuIhRingProgram prog {};
        assert(amdgpuBuildIhRingConfig(cfg, &prog) == kM6Ok);
        if (!(prog.ihBase == 0x01202000u && prog.ihBaseHi == 0x0u)) {
            std::fprintf(stderr,
                         "IH base mismatch: addr=0x%llx ihBase=0x%x ihBaseHi=0x%x rbCntlEnabled=0x%x\n",
                         static_cast<unsigned long long>(cfg.ihRingPhysAddr),
                         prog.ihBase,
                         prog.ihBaseHi,
                         prog.rbCntlEnabled);
            return 1;
        }
        assert(((prog.rbCntlEnabled >> 1) & 0x1Fu) == 14u);

        // Verify bits above bit 39 (>> 40) populate ihBaseHi cleanly
        AMDGpuIhRingConfig hiCfg = cfg;
        hiCfg.ihRingPhysAddr = 0x0000010020200000ULL;
        AMDGpuIhRingProgram hiProg {};
        assert(amdgpuBuildIhRingConfig(hiCfg, &hiProg) == kM6Ok);
        assert(hiProg.ihBase == 0x02020000u && hiProg.ihBaseHi == 0x1u);

        MockGpuMmio mock {};
        AMDGpuMmioOps ops { &mock, MockGpuMmio::sRead32, MockGpuMmio::sWrite32, MockGpuMmio::sDelayUs };
        AMDGpuM6StatusOut st {};
        amdgpuResetM6Status(&st);

        assert(amdgpuInitIhRing(&ops, &regs, &prog, true, &st) == kM6OkDryRun);
        assert(mock.writes.empty() && (st.m6Flags & kM6FlagIhDryRun) != 0u);

        assert(amdgpuInitIhRing(&ops, &regs, &prog, false, &st) == kM6Ok);
        assert(mock.writes.size() == 9u);
        assert(mock.writes[0].reg == regs.ihRbCntl && (mock.writes[0].val & kIhRbCntlEnableBit) == 0u);
        assert(mock.writes[7].reg == regs.ihRbCntl && (mock.writes[7].val & kIhRbCntlEnableBit) != 0u);
        assert(mock.writes[8].reg == regs.ihCntl && mock.writes[8].val == kIhCntlIntrEnBit);
        assert((st.m6Flags & kM6FlagIhLive) != 0u);

        assert(amdgpuIhPendingBytes(64u, 65504u, 65536u, 32u) == 96u);
        assert(amdgpuIhPendingBytes(33u, 0u, 65536u, 32u) == 0u);

        const uint32_t iv32[8] = {
            (0x03u << 24) | (0x02u << 16) | (0xB5u << 8) | 0x0Au,
            0xDEADBEEFu,
            (0x1234u << 16) | 0x0056u,
            0u,
            0xCAFEBABEu, 0x11111111u, 0x22222222u, 0x33333333u,
        };
        AMDGpuIhDecodedIv dec {};
        assert(amdgpuDecodeIhEntry(iv32, 32u, &dec));
        assert(dec.clientId == 0x0Au && dec.srcId == 0xB5u && dec.ringId == 0x02u && dec.vmId == 0x03u);
        assert(dec.pasId == 0x1234u && dec.timestamp == 0x00000056DEADBEEFULL);
        assert(dec.srcData[0] == 0xCAFEBABEu && dec.srcData[3] == 0x33333333u);
        assert(amdgpuPackIhClientSrc(dec) == 0x0302B50Au);

        const uint32_t iv16[4] = {
            (0x01u << 24) | (0x04u << 16) | (0x92u << 8) | 0x07u,
            0x11223344u,
            0x0009u,
            0xABCDEF01u,
        };
        assert(amdgpuDecodeIhEntry(iv16, 16u, &dec));
        assert(dec.clientId == 0x07u && dec.srcId == 0x92u && dec.srcData[0] == 0xABCDEF01u);

        mock.writes.clear();
        mock.deadMmio = true;
        assert(amdgpuInitIhRing(&ops, &regs, &prog, false, &st) == kM6ErrDeadMmio);
        assert(mock.writes.empty());
    }

    std::printf("hw_init_test: all assertions passed.\n");
    return 0;
}