#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace chainmouth
{
    // Official M5Stack Chain UART protocol constants (m5stack/M5Chain, SKU U218).
    static constexpr uint8_t  kPackHeadHigh          = 0xAA;
    static constexpr uint8_t  kPackHeadLow           = 0x55;
    static constexpr uint8_t  kPackEndHigh           = 0x55;
    static constexpr uint8_t  kPackEndLow            = 0xAA;
    static constexpr size_t   kPackMinSize           = 9;
    static constexpr uint8_t  kBroadcastId           = 0xFF;

    static constexpr uint8_t  kCmdGetDeviceType      = 0xFB;
    static constexpr uint8_t  kCmdHeartbeat          = 0xFD;
    static constexpr uint8_t  kCmdEnum               = 0xFE;

    static constexpr uint16_t kDeviceTypeChainRgb    = 0x000E; // U218 Chain RGB 8x8 matrix

    static constexpr uint8_t  kCmdRgbSetMode         = 0x10;
    static constexpr uint8_t  kCmdRgbSetDisplayBuf   = 0x31;
    static constexpr uint8_t  kCmdRgbSetRotation     = 0xE0;
    static constexpr uint8_t  kCmdRgbSetBrightness   = 0xE2;
    static constexpr uint8_t  kCmdRgbClear           = 0xE4;

    static constexpr uint8_t  kRgbPixelMode          = 0x00;
    static constexpr uint8_t  kSaveFlashDisable      = 0x00;

    static constexpr uint16_t kHub75Width            = 64;
    static constexpr uint16_t kHub75Height           = 32;
    static constexpr int      kMouthScanMinX         = 28;
    static constexpr int      kMouthMaxGy            = 12;
    static constexpr int      kBridgeWindowCols      = 6;
    static constexpr uint16_t kLitLumaThreshold      = 12; // R+G+B >= 12 counts as lit

    inline uint8_t CalculateCrc8(const uint8_t *packet, size_t totalLen)
    {
        if (!packet || totalLen < kPackMinSize) return 0;
        uint8_t sum = 0;
        for (size_t i = 4; i < totalLen - 3; ++i)
        {
            sum = static_cast<uint8_t>(sum + packet[i]);
        }
        return sum;
    }

    // Builds an M5Chain UART frame into outBuf. Returns total frame bytes, or 0 on overflow.
    inline size_t BuildPacket(uint8_t id, uint8_t cmd,
                              const uint8_t *payload, uint16_t payloadLen,
                              uint8_t *outBuf, size_t outCap)
    {
        const size_t totalLen = static_cast<size_t>(payloadLen) + kPackMinSize;
        if (!outBuf || outCap < totalLen) return 0;
        if (payloadLen > 0 && !payload) return 0;

        const uint16_t cmdSize = static_cast<uint16_t>(payloadLen + 3u);
        outBuf[0] = kPackHeadHigh;
        outBuf[1] = kPackHeadLow;
        outBuf[2] = static_cast<uint8_t>(cmdSize & 0xFFu);
        outBuf[3] = static_cast<uint8_t>((cmdSize >> 8) & 0xFFu);
        outBuf[4] = id;
        outBuf[5] = cmd;
        if (payloadLen > 0)
        {
            std::memcpy(outBuf + 6, payload, payloadLen);
        }
        outBuf[totalLen - 3] = CalculateCrc8(outBuf, totalLen);
        outBuf[totalLen - 2] = kPackEndHigh;
        outBuf[totalLen - 1] = kPackEndLow;
        return totalLen;
    }

    inline bool ValidatePacket(const uint8_t *packet, size_t totalLen)
    {
        if (!packet || totalLen < kPackMinSize) return false;
        if (packet[0] != kPackHeadHigh || packet[1] != kPackHeadLow) return false;
        if (packet[totalLen - 2] != kPackEndHigh || packet[totalLen - 1] != kPackEndLow) return false;

        const uint16_t cmdSize = static_cast<uint16_t>(packet[2]) |
                                 (static_cast<uint16_t>(packet[3]) << 8);
        if (static_cast<size_t>(cmdSize) + 6u != totalLen) return false;

        return CalculateCrc8(packet, totalLen) == packet[totalLen - 3];
    }

    inline uint16_t ToRgb565(uint8_t r, uint8_t g, uint8_t b)
    {
        return static_cast<uint16_t>(((static_cast<uint16_t>(r) & 0xF8u) << 8) |
                                     ((static_cast<uint16_t>(g) & 0xFCu) << 3) |
                                     (static_cast<uint16_t>(b) >> 3));
    }

    inline uint8_t MapBrightnessToPercent(uint8_t hub75Brightness, uint8_t maxPercent = 100)
    {
        if (maxPercent > 100) maxPercent = 100;
        const uint16_t scaled = (static_cast<uint16_t>(hub75Brightness) * maxPercent + 127u) / 255u;
        return static_cast<uint8_t>(scaled > maxPercent ? maxPercent : scaled);
    }

    // Converts a 64x32 RGB888 HUB75 framebuffer into two vertically stacked 8x8 RGB565
    // buffers for the front mouth bridge (outTop = gy 15..8, outBottom = gy 7..0).
    //
    // In normal 3D face mode (!mediaMode):
    //   1. Locates the front-most lit mouth column `frontX` across gy=0..12 (x=63..28),
    //      automatically adapting to any animation JSON's x_offset / morph pose.
    //   2. Maps the front 6 columns [frontX-5 .. frontX] across half-columns c=0..3,
    //      horizontally bridging from the first lit column to the center and mirroring
    //      left/right so the two side HUB75 panels connect cleanly across the snout.
    //   3. Clears both panels to black when the mouth is hidden (HideMouth / blank).
    //
    // In media playback mode (mediaMode == true):
    //   Mirrors the front-most 4 HUB75 columns (x=60..63) cleanly without smearing.
    inline void BuildBridgeFrames(const uint8_t *rgb888,
                                  bool mediaMode,
                                  int8_t yOffset,
                                  uint16_t outTop[64],
                                  uint16_t outBottom[64])
    {
        std::memset(outTop, 0, 64 * sizeof(uint16_t));
        std::memset(outBottom, 0, 64 * sizeof(uint16_t));
        if (!rgb888) return;

        auto pixelPtr = [rgb888](int gx, int gy) -> const uint8_t * {
            return rgb888 + (static_cast<size_t>(gy) * kHub75Width + static_cast<size_t>(gx)) * 3u;
        };

        auto lumaOf = [](const uint8_t *px) -> uint16_t {
            return static_cast<uint16_t>(px[0]) + static_cast<uint16_t>(px[1]) + static_cast<uint16_t>(px[2]);
        };

        auto writeOut = [outTop, outBottom](int oy, int col, uint16_t color565) {
            if (oy < 8)
                outTop[oy * 8 + col] = color565;
            else
                outBottom[(oy - 8) * 8 + col] = color565;
        };

        if (mediaMode)
        {
            for (int oy = 0; oy < 16; ++oy)
            {
                const int gy = (15 - oy) + yOffset;
                if (gy < 0 || gy >= kHub75Height) continue;
                for (int c = 0; c < 4; ++c)
                {
                    const int gx = 60 + c;
                    const uint8_t *px = pixelPtr(gx, gy);
                    const uint16_t col565 = ToRgb565(px[0], px[1], px[2]);
                    writeOut(oy, c, col565);
                    writeOut(oy, 7 - c, col565);
                }
            }
            return;
        }

        // Find the front-most lit mouth column (scanning inward from snout edge x=63).
        int frontX = -1;
        for (int gx = kHub75Width - 1; gx >= kMouthScanMinX && frontX < 0; --gx)
        {
            for (int mouthRow = 0; mouthRow <= kMouthMaxGy; ++mouthRow)
            {
                const int gy = mouthRow + yOffset;
                if (gy < 0 || gy >= kHub75Height) continue;
                if (lumaOf(pixelPtr(gx, gy)) >= kLitLumaThreshold)
                {
                    frontX = gx;
                    break;
                }
            }
        }

        if (frontX < 0) return;

        for (int oy = 0; oy < 16; ++oy)
        {
            const int gy = (15 - oy) + yOffset;
            if (gy < 0 || gy >= kHub75Height) continue;

            uint16_t halfColors[4] = {0, 0, 0, 0};
            bool halfLit[4] = {false, false, false, false};
            int firstLit = -1;

            for (int c = 0; c < 4; ++c)
            {
                int x0 = frontX - (kBridgeWindowCols - 1) + (c * kBridgeWindowCols) / 4;
                int x1 = frontX - (kBridgeWindowCols - 1) + ((c + 1) * kBridgeWindowCols - 1) / 4;
                if (x0 < 0) x0 = 0;
                if (x1 >= kHub75Width) x1 = kHub75Width - 1;

                uint16_t bestLuma = 0;
                uint16_t bestColor = 0;
                for (int gx = x0; gx <= x1; ++gx)
                {
                    const uint8_t *px = pixelPtr(gx, gy);
                    const uint16_t luma = lumaOf(px);
                    if (luma >= kLitLumaThreshold && luma > bestLuma)
                    {
                        bestLuma = luma;
                        bestColor = ToRgb565(px[0], px[1], px[2]);
                    }
                }
                if (bestLuma >= kLitLumaThreshold)
                {
                    halfLit[c] = true;
                    halfColors[c] = bestColor;
                    if (firstLit < 0) firstLit = c;
                }
            }

            if (firstLit < 0) continue;

            uint16_t carry = halfColors[firstLit];
            for (int c = firstLit; c < 4; ++c)
            {
                if (halfLit[c]) carry = halfColors[c];
                writeOut(oy, c, carry);
                writeOut(oy, 7 - c, carry);
            }
        }
    }
}
