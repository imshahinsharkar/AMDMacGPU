// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <cassert>
#include <cstdio>
#include <cstring>
#include "../kext/Framebuffer/AMDGPUDcnAux.hpp"

struct MockAuxDevice {
    uint32_t base = 0x1F50u;
    bool     deadMmio = false;
    bool     forceTimeout = false;
    uint32_t deferBudget = 2u; // Inject 2 AUX_I2C_DEFER replies to verify retry logic

    uint32_t auxControl = 0u;
    uint32_t auxStatus  = 0u;
    uint8_t  txFifo[32] = {};
    uint8_t  rxFifo[32] = {};
    uint32_t readIdx    = 0u;

    uint8_t  edid[256]  = {};
    uint32_t i2cCursor  = 0u;
    uint32_t stopCount  = 0u;

    static uint32_t sRead32(void *ctx, uint32_t reg) {
        auto *m = static_cast<MockAuxDevice *>(ctx);
        if (m->deadMmio) return 0xFFFFFFFFu;
        const uint32_t off = reg - m->base;
        if (off == kAuxRegControl) return m->auxControl;
        if (off == kAuxRegSwStatus) return m->auxStatus;
        if (off == kAuxRegSwData) {
            const uint8_t b = (m->readIdx < sizeof(m->rxFifo)) ? m->rxFifo[m->readIdx] : 0u;
            return static_cast<uint32_t>(b) << kAuxSwDataShift;
        }
        return 0u;
    }

    static void sWrite32(void *ctx, uint32_t reg, uint32_t val) {
        auto *m = static_cast<MockAuxDevice *>(ctx);
        if (m->deadMmio) return;
        const uint32_t off = reg - m->base;

        if (off == kAuxRegControl) {
            m->auxControl = val;
        } else if (off == kAuxRegInterruptControl) {
            if ((val & kAuxSwDoneAck) != 0u) m->auxStatus = 0u;
        } else if (off == kAuxRegSwData) {
            const uint32_t idx = (val >> kAuxSwIndexShift) & 0x1Fu;
            if ((val & kAuxSwDataRwRead) != 0u) {
                m->readIdx = idx;
            } else {
                m->txFifo[idx] = static_cast<uint8_t>((val >> kAuxSwDataShift) & 0xFFu);
            }
        } else if (off == kAuxRegSwControl && (val & kAuxSwGo) != 0u) {
            if (m->forceTimeout) {
                m->auxStatus = kAuxSwDone | kAuxSwRxTimeout;
                return;
            }
            const uint32_t wrBytes = (val >> kAuxSwWrBytesShift) & 0x1Fu;
            const uint8_t cmd      = static_cast<uint8_t>((m->txFifo[0] >> 4) & 0x0Fu);
            const uint32_t addr    = (static_cast<uint32_t>(m->txFifo[0] & 0x0Fu) << 16) |
                                     (static_cast<uint32_t>(m->txFifo[1]) << 8) |
                                     static_cast<uint32_t>(m->txFifo[2]);
            assert(addr == kEdidI2cSlaveAddr);

            if (m->deferBudget > 0u) {
                --m->deferBudget;
                m->rxFifo[0] = static_cast<uint8_t>(kDpAuxReplyI2cDefer << 4);
                m->auxStatus = kAuxSwDone | (1u << kAuxSwReplyCountShift);
                return;
            }

            if ((cmd & 0x01u) == 0u) {
                // I2C_WRITE (offset set or STOP)
                if (wrBytes == 3u && (cmd & kDpAuxI2cMot) == 0u) {
                    ++m->stopCount;
                } else if (wrBytes >= 5u) {
                    m->i2cCursor = m->txFifo[4];
                }
                m->rxFifo[0] = static_cast<uint8_t>(kDpAuxReplyAck << 4);
                m->auxStatus = kAuxSwDone | (1u << kAuxSwReplyCountShift);
            } else {
                // I2C_READ burst
                const uint32_t reqLen = static_cast<uint32_t>(m->txFifo[3]) + 1u;
                m->rxFifo[0] = static_cast<uint8_t>(kDpAuxReplyAck << 4);
                for (uint32_t i = 0; i < reqLen; ++i) {
                    m->rxFifo[1u + i] = m->edid[(m->i2cCursor + i) & 0xFFu];
                }
                m->i2cCursor += reqLen;
                m->auxStatus = kAuxSwDone | ((1u + reqLen) << kAuxSwReplyCountShift);
            }
        }
    }

    static void sDelayUs(void *, uint32_t) {}
};

static void fillValid256ByteEdid(uint8_t *edid) {
    std::memset(edid, 0, 256);
    const uint8_t hdr[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    std::memcpy(edid, hdr, 8);
    const uint16_t mfg = static_cast<uint16_t>((1u << 10) | (13u << 5) | 4u); // "AMD"
    edid[8]   = static_cast<uint8_t>(mfg >> 8);
    edid[9]   = static_cast<uint8_t>(mfg & 0xFFu);
    edid[18]  = 1u;
    edid[19]  = 4u;
    edid[126] = 1u; // Advertise Block 1

    uint8_t sum0 = 0u;
    for (size_t i = 0; i < 127u; ++i) sum0 = static_cast<uint8_t>(sum0 + edid[i]);
    edid[127] = static_cast<uint8_t>(0u - sum0);

    edid[128] = 0x02u; // CEA-861 tag
    edid[129] = 0x03u;
    edid[130] = 4u;
    uint8_t sum1 = 0u;
    for (size_t i = 0; i < 127u; ++i) sum1 = static_cast<uint8_t>(sum1 + edid[128u + i]);
    edid[255] = static_cast<uint8_t>(0u - sum1);
}

int main() {
    // 1. Successful 256-byte EDID read over DP AUX with DEFER retries
    {
        MockAuxDevice mock {};
        fillValid256ByteEdid(mock.edid);

        AMDGpuAuxMmioOps ops { &mock, MockAuxDevice::sRead32, MockAuxDevice::sWrite32, MockAuxDevice::sDelayUs };
        AMDGpuDcnAuxChannel aux(ops, mock.base);

        uint8_t out[256] = {};
        size_t outLen = 0u;
        assert(aux.readFullEdid(out, sizeof(out), &outLen) == kAuxOk);
        assert(outLen == 256u);
        assert(std::memcmp(out, mock.edid, 256u) == 0);
        assert(mock.deferBudget == 0u);  // Verified retry path executed
        assert(mock.stopCount == 2u);    // Clean I2C STOP after Block 0 and Block 1
    }

    // 2. Dead MMIO (0xFFFFFFFF) must fail immediately with kAuxErrDeadMmio
    {
        MockAuxDevice mock {};
        mock.deadMmio = true;

        AMDGpuAuxMmioOps ops { &mock, MockAuxDevice::sRead32, MockAuxDevice::sWrite32, MockAuxDevice::sDelayUs };
        AMDGpuDcnAuxChannel aux(ops, mock.base);

        uint8_t out[128] = {};
        size_t outLen = 0u;
        assert(aux.readFullEdid(out, sizeof(out), &outLen) == kAuxErrDeadMmio);
        assert(outLen == 0u);
    }

    // 3. Hardware RX timeout must fail cleanly with kAuxErrRxError
    {
        MockAuxDevice mock {};
        mock.forceTimeout = true;

        AMDGpuAuxMmioOps ops { &mock, MockAuxDevice::sRead32, MockAuxDevice::sWrite32, MockAuxDevice::sDelayUs };
        AMDGpuDcnAuxChannel aux(ops, mock.base);

        uint8_t out[128] = {};
        size_t outLen = 0u;
        assert(aux.readFullEdid(out, sizeof(out), &outLen) == kAuxErrRxError);
        assert(outLen == 0u);
    }

    std::printf("dcn_aux_test: all assertions passed.\n");
    return 0;
}
