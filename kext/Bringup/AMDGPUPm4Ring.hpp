// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_PM4_RING_HPP
#define AMDGPU_PM4_RING_HPP

#include <stddef.h>
#include <stdint.h>
#include "AMDGPUDeviceTable.hpp"

// AMD PM4 Type-3 packet opcodes (GFX9 / RDNA 2 / RDNA 3 / RDNA 4)
static constexpr uint8_t  kPm4OpNop                    = 0x10u;
static constexpr uint8_t  kPm4OpWriteData              = 0x37u;
static constexpr uint8_t  kPm4OpIndirectBuffer         = 0x3Fu;
static constexpr uint8_t  kPm4OpReleaseMem             = 0x49u;

// Single-dword NOP: PACKET3(PACKET3_NOP, 0x3FFF)
static constexpr uint32_t kPm4NopPacket                = 0xFFFF1000u;
static constexpr uint32_t kPm4MaxIbDwords              = 0x000FFFFFu;
static constexpr uint32_t kPm4RingAlignDwords          = 8u; // 32-byte alignment

// PACKET3_WRITE_DATA control bits (ME engine -> memory, write-confirm enabled)
static constexpr uint32_t kPm4WriteDataDstSelMem       = 5u << 8;
static constexpr uint32_t kPm4WriteDataWrConfirm       = 1u << 20;
static constexpr uint32_t kPm4WriteDataEngineMe        = 1u << 30;
static constexpr uint32_t kPm4WriteDataCtrlFence       =
    kPm4WriteDataDstSelMem | kPm4WriteDataWrConfirm | kPm4WriteDataEngineMe;

// PACKET3_RELEASE_MEM control bits (EOP cache flush + 64-bit immediate write to memory)
static constexpr uint32_t kPm4ReleaseMemEventTypeTs    = 0x14u;     // CACHE_FLUSH_AND_INV_TS_EVENT
static constexpr uint32_t kPm4ReleaseMemEventIndexEop  = 5u << 8;   // EOP
static constexpr uint32_t kPm4ReleaseMemTcWbAction     = 1u << 15;
static constexpr uint32_t kPm4ReleaseMemTcl1Action     = 1u << 16;
static constexpr uint32_t kPm4ReleaseMemTcAction       = 1u << 17;
static constexpr uint32_t kPm4ReleaseMemEventCtrl      =
    kPm4ReleaseMemEventTypeTs | kPm4ReleaseMemEventIndexEop |
    kPm4ReleaseMemTcWbAction | kPm4ReleaseMemTcl1Action | kPm4ReleaseMemTcAction;
static constexpr uint32_t kPm4ReleaseMemDataSel64Bit   = 2u << 29;  // 64-bit immediate data, no IRQ

// Writeback (WB) page 64-bit slot indices (each slot = 8 bytes)
static constexpr uint32_t kWbSlotFence                 = 0u; // byte offset 0x00
static constexpr uint32_t kWbSlotRptr                  = 1u; // byte offset 0x08
static constexpr uint32_t kWbSlotWptr                  = 2u; // byte offset 0x10

static inline constexpr uint32_t amdgpuPm4Packet3(uint8_t op, uint32_t countMinusOne) {
    return (3u << 30) |
           ((countMinusOne & 0x3FFFu) << 16) |
           (static_cast<uint32_t>(op) << 8);
}

static inline uint32_t amdgpuDefaultGfxDoorbellDwordOffset(AMDGpuFamily family) {
    // Standard 64-bit aligned GFX_RING0 doorbell dword index inside BAR2
    // (Linux amdgpu_doorbell_index: 64-bit slot index << 1 -> dword offset)
    switch (family) {
        case kAmddgpuFamilyVega: return 0x0040u; // slot 0x20 (byte offset 0x100)
        case kAmddgpuFamilyNavi2: return 0x0060u; // slot 0x30 (byte offset 0x180)
        case kAmddgpuFamilyNavi3: return 0x0060u; // slot 0x30 (byte offset 0x180)
        case kAmddgpuFamilyNavi4: return 0x0060u; // slot 0x30 (byte offset 0x180)
        default:             return 0x0040u;
    }
}

static inline bool amdgpuIsPowerOfTwo(uint32_t value) {
    return value != 0u && (value & (value - 1u)) == 0u;
}

// Zero-allocation PM4 Type-3 circular command ring & 64-bit fence tracker.
class AMDGpuPm4Ring {
public:
    void reset() {
        fRingCpu             = nullptr;
        fWbCpu               = nullptr;
        fRingSizeDwords      = 0u;
        fPtrMask             = 0u;
        fDoorbellDwordOffset = 0u;
        fRingGpuAddr         = 0ULL;
        fWbGpuAddr           = 0ULL;
        fWptr                = 0ULL;
        fLastSubmittedFence  = 0ULL;
    }

    bool init(uint32_t *ringCpu,
              uint32_t sizeDwords,
              uint64_t ringGpuAddr,
              volatile uint64_t *wbCpu,
              uint64_t wbGpuAddr,
              uint32_t doorbellDwordOffset) {
        reset();
        if (!ringCpu || !wbCpu || !amdgpuIsPowerOfTwo(sizeDwords) || sizeDwords < 256u) {
            return false;
        }
        if ((ringGpuAddr & 3ULL) != 0ULL || (wbGpuAddr & 7ULL) != 0ULL) {
            return false;
        }

        fRingCpu             = ringCpu;
        fWbCpu               = wbCpu;
        fRingSizeDwords      = sizeDwords;
        fPtrMask             = sizeDwords - 1u;
        fDoorbellDwordOffset = doorbellDwordOffset;
        fRingGpuAddr         = ringGpuAddr;
        fWbGpuAddr           = wbGpuAddr;
        fWptr                = 0ULL;
        fLastSubmittedFence  = 0ULL;

        fWbCpu[kWbSlotFence] = 0ULL;
        fWbCpu[kWbSlotRptr]  = 0ULL;
        fWbCpu[kWbSlotWptr]  = 0ULL;
        return true;
    }

    bool isReady() const {
        return fRingCpu != nullptr && fWbCpu != nullptr && fRingSizeDwords > 0u;
    }

    void writeDword(uint32_t dw) {
        if (!isReady()) return;
        fRingCpu[static_cast<uint32_t>(fWptr) & fPtrMask] = dw;
        ++fWptr;
    }

    uint32_t emitNop(uint32_t countDwords) {
        if (!isReady() || countDwords == 0u) return 0u;

        uint32_t remaining = countDwords;
        while (remaining > 0u) {
            if (remaining == 1u) {
                writeDword(kPm4NopPacket);
                --remaining;
            } else {
                const uint32_t chunk = (remaining > 0x3FFFu) ? 0x3FFFu : remaining;
                writeDword(amdgpuPm4Packet3(kPm4OpNop, chunk - 2u));
                for (uint32_t i = 1u; i < chunk; ++i) {
                    writeDword(0u);
                }
                remaining -= chunk;
            }
        }
        return countDwords;
    }

    uint32_t padToAlign(uint32_t alignDwords) {
        if (!isReady() || !amdgpuIsPowerOfTwo(alignDwords)) return 0u;
        const uint32_t mask = alignDwords - 1u;
        const uint32_t rem  = static_cast<uint32_t>(fWptr) & mask;
        if (rem == 0u) return 0u;
        return emitNop(alignDwords - rem);
    }

    bool emitIndirectBuffer(uint64_t ibGpuAddr, uint32_t ibDwordCount, uint32_t vmid = 0u) {
        if (!isReady()) return false;
        if ((ibGpuAddr & 3ULL) != 0ULL || ibDwordCount == 0u || ibDwordCount > kPm4MaxIbDwords) {
            return false;
        }

        writeDword(amdgpuPm4Packet3(kPm4OpIndirectBuffer, 2u));
        writeDword(static_cast<uint32_t>(ibGpuAddr & 0xFFFFFFFCULL));
        writeDword(static_cast<uint32_t>(ibGpuAddr >> 32));
        writeDword((ibDwordCount & kPm4MaxIbDwords) | ((vmid & 0xFu) << 24));
        return true;
    }

    bool emitFenceWriteData64(uint64_t seq) {
        if (!isReady()) return false;
        const uint64_t addr = fenceGpuAddr();

        writeDword(amdgpuPm4Packet3(kPm4OpWriteData, 4u));
        writeDword(kPm4WriteDataCtrlFence);
        writeDword(static_cast<uint32_t>(addr & 0xFFFFFFFCULL));
        writeDword(static_cast<uint32_t>(addr >> 32));
        writeDword(static_cast<uint32_t>(seq & 0xFFFFFFFFULL));
        writeDword(static_cast<uint32_t>(seq >> 32));
        return true;
    }

    bool emitFenceReleaseMem64(uint64_t seq) {
        if (!isReady()) return false;
        const uint64_t addr = fenceGpuAddr();

        writeDword(amdgpuPm4Packet3(kPm4OpReleaseMem, 6u));
        writeDword(kPm4ReleaseMemEventCtrl);
        writeDword(kPm4ReleaseMemDataSel64Bit);
        writeDword(static_cast<uint32_t>(addr & 0xFFFFFFF8ULL));
        writeDword(static_cast<uint32_t>(addr >> 32));
        writeDword(static_cast<uint32_t>(seq & 0xFFFFFFFFULL));
        writeDword(static_cast<uint32_t>(seq >> 32));
        writeDword(0u); // int_ctxid
        return true;
    }

    uint64_t allocateFenceSeq() {
        ++fLastSubmittedFence;
        return fLastSubmittedFence;
    }

    void publishWptrPoll() {
        if (!isReady()) return;
        fWbCpu[kWbSlotWptr] = fWptr;
    }

    void completeDryRun(uint64_t seq) {
        if (!isReady()) return;
        fWbCpu[kWbSlotWptr]  = fWptr;
        fWbCpu[kWbSlotRptr]  = fWptr;
        fWbCpu[kWbSlotFence] = seq;
    }

    uint64_t readCompletedFence() const {
        return isReady() ? fWbCpu[kWbSlotFence] : 0ULL;
    }

    uint64_t readRptr() const {
        return isReady() ? fWbCpu[kWbSlotRptr] : 0ULL;
    }

    uint64_t fenceGpuAddr() const { return fWbGpuAddr + static_cast<uint64_t>(kWbSlotFence) * 8ULL; }
    uint64_t rptrGpuAddr() const  { return fWbGpuAddr + static_cast<uint64_t>(kWbSlotRptr) * 8ULL; }
    uint64_t wptrGpuAddr() const  { return fWbGpuAddr + static_cast<uint64_t>(kWbSlotWptr) * 8ULL; }

    uint32_t sizeDwords() const          { return fRingSizeDwords; }
    uint32_t doorbellDwordOffset() const { return fDoorbellDwordOffset; }
    uint64_t ringGpuAddr() const         { return fRingGpuAddr; }
    uint64_t wbGpuAddr() const           { return fWbGpuAddr; }
    uint64_t wptr() const                { return fWptr; }
    uint64_t lastSubmittedFence() const  { return fLastSubmittedFence; }

private:
    uint32_t          *fRingCpu             = nullptr;
    volatile uint64_t *fWbCpu               = nullptr;
    uint32_t           fRingSizeDwords      = 0u;
    uint32_t           fPtrMask             = 0u;
    uint32_t           fDoorbellDwordOffset = 0u;
    uint64_t           fRingGpuAddr         = 0ULL;
    uint64_t           fWbGpuAddr           = 0ULL;
    uint64_t           fWptr                = 0ULL;
    uint64_t           fLastSubmittedFence  = 0ULL;
};

#endif // AMDGPU_PM4_RING_HPP
