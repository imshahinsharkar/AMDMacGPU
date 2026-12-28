// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#ifndef AMDGPU_DCN_AUX_HPP
#define AMDGPU_DCN_AUX_HPP

#include <stddef.h>
#include <stdint.h>
#include "AMDGPUDcnProbe.hpp"

// AMD DCN DP_AUXn relative register dword offsets (from DP_AUXn_AUX_CONTROL)
static constexpr uint32_t kAuxRegControl           = 0x00u; // DP_AUXn_AUX_CONTROL
static constexpr uint32_t kAuxRegSwControl         = 0x01u; // DP_AUXn_AUX_SW_CONTROL
static constexpr uint32_t kAuxRegArbControl        = 0x02u; // DP_AUXn_AUX_ARB_CONTROL
static constexpr uint32_t kAuxRegInterruptControl  = 0x03u; // DP_AUXn_AUX_INTERRUPT_CONTROL
static constexpr uint32_t kAuxRegSwStatus          = 0x04u; // DP_AUXn_AUX_SW_STATUS
static constexpr uint32_t kAuxRegSwData            = 0x06u; // DP_AUXn_AUX_SW_DATA

// AUX_CONTROL bits
static constexpr uint32_t kAuxCtrlEnMask           = 1u << 0;

// AUX_SW_CONTROL bits
static constexpr uint32_t kAuxSwGo                 = 1u << 0;
static constexpr uint32_t kAuxSwWrBytesShift       = 16u;

// AUX_ARB_CONTROL bits
static constexpr uint32_t kAuxArbUseSwReq          = 1u << 3;
static constexpr uint32_t kAuxArbDoneUsing         = 1u << 4;

// AUX_INTERRUPT_CONTROL bits
static constexpr uint32_t kAuxSwDoneAck            = 1u << 1;

// AUX_SW_STATUS bits
static constexpr uint32_t kAuxSwDone               = 1u << 0;
static constexpr uint32_t kAuxSwRxTimeout          = 1u << 7;
static constexpr uint32_t kAuxSwRxOverflow         = 1u << 8;
static constexpr uint32_t kAuxSwRxHpdDiscon        = 1u << 9;
static constexpr uint32_t kAuxSwRxPartialByte      = 1u << 10;
static constexpr uint32_t kAuxSwRxErrorMask        =
    kAuxSwRxTimeout | kAuxSwRxOverflow | kAuxSwRxHpdDiscon | kAuxSwRxPartialByte;
static constexpr uint32_t kAuxSwReplyCountShift    = 24u;
static constexpr uint32_t kAuxSwReplyCountMask     = 0x1Fu;

// AUX_SW_DATA bits
static constexpr uint32_t kAuxSwDataRwRead         = 1u << 0;
static constexpr uint32_t kAuxSwDataShift          = 8u;
static constexpr uint32_t kAuxSwIndexShift         = 16u;
static constexpr uint32_t kAuxSwAutoIncDisable     = 1u << 31;

// DisplayPort v1.2+ I2C-over-AUX request/reply command nibbles
static constexpr uint8_t  kDpAuxI2cWrite           = 0x00u;
static constexpr uint8_t  kDpAuxI2cRead            = 0x01u;
static constexpr uint8_t  kDpAuxI2cMot             = 0x04u;
static constexpr uint8_t  kDpAuxReplyAck           = 0x00u;
static constexpr uint8_t  kDpAuxReplyDefer         = 0x02u;
static constexpr uint8_t  kDpAuxReplyI2cDefer      = 0x08u;

static constexpr uint32_t kEdidI2cSlaveAddr        = 0x50u;
static constexpr uint32_t kAuxMaxPayloadBytes      = 16u;
static constexpr uint32_t kAuxPollMaxIters         = 200u;
static constexpr uint32_t kAuxDeferMaxRetries      = 8u;

enum AMDGpuAuxStatus : int32_t {
    kAuxOk             = 0,
    kAuxErrInvalidArg  = -1,
    kAuxErrDeadMmio    = -2,
    kAuxErrTimeout     = -3,
    kAuxErrRxError     = -4,
    kAuxErrNack        = -5,
    kAuxErrDeferLimit  = -6,
    kAuxErrShortReply  = -7,
    kAuxErrBadEdid     = -8,
};

struct AMDGpuAuxMmioOps {
    void *ctx;
    uint32_t (*read32)(void *ctx, uint32_t dwordReg);
    void (*write32)(void *ctx, uint32_t dwordReg, uint32_t value);
    void (*delayUs)(void *ctx, uint32_t microseconds);
};

class AMDGpuDcnAuxChannel {
public:
    AMDGpuDcnAuxChannel(const AMDGpuAuxMmioOps &ops, uint32_t auxBaseDword)
        : fOps(ops), fBase(auxBaseDword) {}

    AMDGpuAuxStatus transfer(uint8_t cmdNibble,
                             uint32_t addr20,
                             const uint8_t *txData,
                             uint8_t txLen,
                             uint8_t *rxData,
                             uint8_t rxExpectedLen,
                             uint8_t *rxActualLenOut = nullptr) {
        if (rxActualLenOut) *rxActualLenOut = 0u;
        if (!fOps.read32 || !fOps.write32) return kAuxErrInvalidArg;
        if (txLen > kAuxMaxPayloadBytes || rxExpectedLen > kAuxMaxPayloadBytes) {
            return kAuxErrInvalidArg;
        }
        if ((txLen > 0u && !txData) || (rxExpectedLen > 0u && !rxData)) {
            return kAuxErrInvalidArg;
        }

        // Guard against unmapped / clock-gated AUX block before issuing any write
        const uint32_t ctrlBefore = fOps.read32(fOps.ctx, fBase + kAuxRegControl);
        if (ctrlBefore == 0xFFFFFFFFu) {
            return kAuxErrDeadMmio;
        }

        // Build DP AUX request packet (3-byte header + optional length byte + payload)
        uint8_t req[4u + kAuxMaxPayloadBytes] = {};
        req[0] = static_cast<uint8_t>(((cmdNibble & 0x0Fu) << 4) | ((addr20 >> 16) & 0x0Fu));
        req[1] = static_cast<uint8_t>((addr20 >> 8) & 0xFFu);
        req[2] = static_cast<uint8_t>(addr20 & 0xFFu);

        uint32_t reqBytes = 3u;
        const bool isRead = (cmdNibble & 0x01u) != 0u;
        if (isRead) {
            if (rxExpectedLen > 0u) {
                req[3] = static_cast<uint8_t>(rxExpectedLen - 1u);
                reqBytes = 4u;
            }
        } else if (txLen > 0u) {
            req[3] = static_cast<uint8_t>(txLen - 1u);
            for (uint8_t i = 0; i < txLen; ++i) {
                req[4u + i] = txData[i];
            }
            reqBytes = 4u + txLen;
        }

        // Enable AUX controller & claim SW arbitration cleanly
        if ((ctrlBefore & kAuxCtrlEnMask) == 0u) {
            fOps.write32(fOps.ctx, fBase + kAuxRegControl, ctrlBefore | kAuxCtrlEnMask);
        }
        fOps.write32(fOps.ctx, fBase + kAuxRegArbControl, kAuxArbUseSwReq);

        AMDGpuAuxStatus finalStatus = kAuxErrDeferLimit;

        for (uint32_t attempt = 0; attempt < kAuxDeferMaxRetries; ++attempt) {
            // Clear stale DONE status before launching transaction
            fOps.write32(fOps.ctx, fBase + kAuxRegInterruptControl, kAuxSwDoneAck);

            // Load request bytes into AUX_SW_DATA FIFO using explicit indices
            for (uint32_t i = 0; i < reqBytes; ++i) {
                const uint32_t word =
                    kAuxSwAutoIncDisable |
                    ((i & 0x1Fu) << kAuxSwIndexShift) |
                    (static_cast<uint32_t>(req[i]) << kAuxSwDataShift);
                fOps.write32(fOps.ctx, fBase + kAuxRegSwData, word);
            }

            // Trigger SW AUX transaction
            const uint32_t swCtrl = ((reqBytes & 0x1Fu) << kAuxSwWrBytesShift) | kAuxSwGo;
            fOps.write32(fOps.ctx, fBase + kAuxRegSwControl, swCtrl);

            // Poll AUX_SW_STATUS for DONE
            uint32_t status = 0u;
            bool done = false;
            for (uint32_t poll = 0; poll < kAuxPollMaxIters; ++poll) {
                status = fOps.read32(fOps.ctx, fBase + kAuxRegSwStatus);
                if (status == 0xFFFFFFFFu) {
                    finalStatus = kAuxErrDeadMmio;
                    done = false;
                    break;
                }
                if ((status & kAuxSwDone) != 0u) {
                    done = true;
                    break;
                }
                if (fOps.delayUs) fOps.delayUs(fOps.ctx, 50u);
            }

            fOps.write32(fOps.ctx, fBase + kAuxRegInterruptControl, kAuxSwDoneAck);

            if (!done) {
                finalStatus = (status == 0xFFFFFFFFu) ? kAuxErrDeadMmio : kAuxErrTimeout;
                break;
            }
            if ((status & kAuxSwRxErrorMask) != 0u) {
                finalStatus = kAuxErrRxError;
                break;
            }

            const uint32_t replyCount = (status >> kAuxSwReplyCountShift) & kAuxSwReplyCountMask;
            if (replyCount == 0u) {
                finalStatus = kAuxErrShortReply;
                break;
            }

            // Read reply byte 0 (status nibble in bits [7:4])
            fOps.write32(fOps.ctx, fBase + kAuxRegSwData,
                         kAuxSwAutoIncDisable | (0u << kAuxSwIndexShift) | kAuxSwDataRwRead);
            const uint32_t hdrWord = fOps.read32(fOps.ctx, fBase + kAuxRegSwData);
            const uint8_t replyByte0 = static_cast<uint8_t>((hdrWord >> kAuxSwDataShift) & 0xFFu);
            const uint8_t replyNibble = static_cast<uint8_t>((replyByte0 >> 4) & 0x0Fu);

            if (replyNibble == kDpAuxReplyDefer || replyNibble == kDpAuxReplyI2cDefer) {
                if (fOps.delayUs) fOps.delayUs(fOps.ctx, 400u);
                continue;
            }
            if (replyNibble != kDpAuxReplyAck) {
                finalStatus = kAuxErrNack;
                break;
            }

            const uint32_t payloadBytes = (replyCount > 1u) ? (replyCount - 1u) : 0u;
            if (isRead && rxExpectedLen > 0u) {
                if (payloadBytes < rxExpectedLen) {
                    finalStatus = kAuxErrShortReply;
                    break;
                }
                for (uint8_t i = 0; i < rxExpectedLen; ++i) {
                    const uint32_t idx = static_cast<uint32_t>(i) + 1u;
                    fOps.write32(fOps.ctx, fBase + kAuxRegSwData,
                                 kAuxSwAutoIncDisable | ((idx & 0x1Fu) << kAuxSwIndexShift) | kAuxSwDataRwRead);
                    const uint32_t dWord = fOps.read32(fOps.ctx, fBase + kAuxRegSwData);
                    rxData[i] = static_cast<uint8_t>((dWord >> kAuxSwDataShift) & 0xFFu);
                }
                if (rxActualLenOut) *rxActualLenOut = rxExpectedLen;
            }

            finalStatus = kAuxOk;
            break;
        }

        // Release SW AUX arbitration
        fOps.write32(fOps.ctx, fBase + kAuxRegArbControl, kAuxArbDoneUsing);
        return finalStatus;
    }

    // Reads a 128-byte EDID block (offset 0 or 128) via I2C-over-AUX from slave 0x50.
    AMDGpuAuxStatus readEdidBlock128(uint8_t byteOffset, uint8_t *out128) {
        if (!out128) return kAuxErrInvalidArg;

        // 1. Write 1-byte EDID starting offset with MOT=1 (repeated start)
        AMDGpuAuxStatus st = transfer(kDpAuxI2cWrite | kDpAuxI2cMot,
                                      kEdidI2cSlaveAddr,
                                      &byteOffset,
                                      1u,
                                      nullptr,
                                      0u);
        if (st != kAuxOk) {
            // Send STOP cleanly to leave sink I2C state idle
            (void)transfer(kDpAuxI2cWrite, kEdidI2cSlaveAddr, nullptr, 0u, nullptr, 0u);
            return st;
        }

        // 2. Read 128 bytes in 8 x 16-byte bursts with MOT=1
        for (uint32_t off = 0u; off < 128u; off += kAuxMaxPayloadBytes) {
            uint8_t got = 0u;
            st = transfer(kDpAuxI2cRead | kDpAuxI2cMot,
                          kEdidI2cSlaveAddr,
                          nullptr,
                          0u,
                          out128 + off,
                          static_cast<uint8_t>(kAuxMaxPayloadBytes),
                          &got);
            if (st != kAuxOk || got != kAuxMaxPayloadBytes) {
                (void)transfer(kDpAuxI2cWrite, kEdidI2cSlaveAddr, nullptr, 0u, nullptr, 0u);
                return (st != kAuxOk) ? st : kAuxErrShortReply;
            }
        }

        // 3. Zero-length I2C_WRITE without MOT sends I2C STOP
        (void)transfer(kDpAuxI2cWrite, kEdidI2cSlaveAddr, nullptr, 0u, nullptr, 0u);
        return kAuxOk;
    }

    // Reads and validates Block 0 (128 B) and optional CEA-861 Block 1 (256 B total).
    AMDGpuAuxStatus readFullEdid(uint8_t *outBuf, size_t maxBytes, size_t *outBytes) {
        if (!outBuf || !outBytes || maxBytes < 128u) return kAuxErrInvalidArg;
        *outBytes = 0u;

        AMDGpuAuxStatus st = readEdidBlock128(0u, outBuf);
        if (st != kAuxOk) return st;

        AMDGpuEdidSummary summary {};
        if (!amdgpuParseEdidBlock0(outBuf, 128u, &summary)) {
            return kAuxErrBadEdid;
        }
        *outBytes = 128u;

        // If sink advertises at least 1 extension block, attempt Block 1 (bytes 128..255)
        if (summary.extensionCount >= 1u && maxBytes >= 256u) {
            if (readEdidBlock128(128u, outBuf + 128u) == kAuxOk &&
                amdgpuValidateEdidChecksum(outBuf + 128u)) {
                *outBytes = 256u;
            }
        }
        return kAuxOk;
    }

private:
    AMDGpuAuxMmioOps fOps;
    uint32_t         fBase;
};

#endif // AMDGPU_DCN_AUX_HPP
