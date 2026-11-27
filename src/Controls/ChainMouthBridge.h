#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include "ChainMouthPolicy.h"

// Optional M5Stack Chain RGB (SKU: U218) front-mouth bridge driver.
//
// Connects 1 or 2 vertically stacked 8x8 U218 modules over UART daisy-chain
// (default GPIO38=RX, GPIO39=TX, 115200 8N1) to bridge the front mouth seam
// between the two side HUB75 panels.
//
// Zero-overhead when absent: if no U218 responds at boot (or UnitOLED owns
// GPIO38/39), Serial1 is closed and no FreeRTOS task is created.
#ifndef CHAIN_MOUTH_ENABLED
  #if defined(TASESP32S3)
    #define CHAIN_MOUTH_ENABLED 1
  #else
    #define CHAIN_MOUTH_ENABLED 0
  #endif
#endif

#ifndef CHAIN_MOUTH_RX_PIN
#define CHAIN_MOUTH_RX_PIN 38
#endif

#ifndef CHAIN_MOUTH_TX_PIN
#define CHAIN_MOUTH_TX_PIN 39
#endif

#ifndef CHAIN_MOUTH_BAUD
#define CHAIN_MOUTH_BAUD 115200
#endif

// 0 = 0 deg, 1 = 90 deg CW, 2 = 180 deg, 3 = 270 deg CW
#ifndef CHAIN_MOUTH_ROTATION
#define CHAIN_MOUTH_ROTATION 0
#endif

// 1 = Top module is Chain ID 1, Bottom module is Chain ID 2; 0 = swapped
#ifndef CHAIN_MOUTH_TOP_ID_FIRST
#define CHAIN_MOUTH_TOP_ID_FIRST 1
#endif

// Vertical HUB75 row offset (0 maps gy=15..0 onto the 8x16 front bridge)
#ifndef CHAIN_MOUTH_Y_OFFSET
#define CHAIN_MOUTH_Y_OFFSET 0
#endif

// Brightness ceiling (0-100%); 100 follows full face brightness range
#ifndef CHAIN_MOUTH_MAX_BRIGHTNESS
#define CHAIN_MOUTH_MAX_BRIGHTNESS 100
#endif

namespace ChainMouthBridge
{
    inline bool detected = false;
    inline bool taskStarted = false;
    inline uint8_t panelCount = 0;
    inline uint8_t topDeviceId = 0;
    inline uint8_t bottomDeviceId = 0;

    inline portMUX_TYPE mailboxMux = portMUX_INITIALIZER_UNLOCKED;
    inline SemaphoreHandle_t frameSem = nullptr;
    inline TaskHandle_t workerTask = nullptr;

    inline uint16_t pendingTop[64] = {};
    inline uint16_t pendingBottom[64] = {};
    inline uint8_t pendingBrightness = 41;
    inline uint32_t pendingSeq = 0;

    inline uint8_t txBuf[160] = {};
    inline uint8_t rxBuf[256] = {};
    inline size_t rxLen = 0;

    inline void DrainRx()
    {
        while (Serial1.available() > 0)
        {
            Serial1.read();
        }
        rxLen = 0;
    }

    inline bool SendAndWaitAck(uint8_t id, uint8_t cmd,
                               const uint8_t *payload, uint16_t payloadLen,
                               uint8_t *outReply, size_t *outReplyLen,
                               uint32_t timeoutMs)
    {
        const size_t pktLen = chainmouth::BuildPacket(id, cmd, payload, payloadLen, txBuf, sizeof(txBuf));
        if (pktLen == 0) return false;

        DrainRx();
        Serial1.write(txBuf, pktLen);

        const uint32_t startMs = millis();
        while ((millis() - startMs) < timeoutMs)
        {
            while (Serial1.available() > 0 && rxLen < sizeof(rxBuf))
            {
                rxBuf[rxLen++] = static_cast<uint8_t>(Serial1.read());
            }

            // Scan rxBuf for a valid matching packet.
            size_t pos = 0;
            while (rxLen >= pos + chainmouth::kPackMinSize)
            {
                if (rxBuf[pos] != chainmouth::kPackHeadHigh || rxBuf[pos + 1] != chainmouth::kPackHeadLow)
                {
                    ++pos;
                    continue;
                }
                const uint16_t cmdSize = static_cast<uint16_t>(rxBuf[pos + 2]) |
                                         (static_cast<uint16_t>(rxBuf[pos + 3]) << 8);
                const size_t frameSize = static_cast<size_t>(cmdSize) + 6u;
                if (frameSize < chainmouth::kPackMinSize || frameSize > sizeof(rxBuf))
                {
                    ++pos;
                    continue;
                }
                if (rxLen < pos + frameSize)
                {
                    break; // Wait for remaining bytes
                }

                const uint8_t *frame = rxBuf + pos;
                if (chainmouth::ValidatePacket(frame, frameSize) &&
                    frame[4] == id && frame[5] == cmd)
                {
                    if (outReply && outReplyLen)
                    {
                        const size_t copyLen = frameSize < *outReplyLen ? frameSize : *outReplyLen;
                        memcpy(outReply, frame, copyLen);
                        *outReplyLen = copyLen;
                    }
                    const size_t rem = rxLen - (pos + frameSize);
                    if (rem > 0) memmove(rxBuf, rxBuf + pos + frameSize, rem);
                    rxLen = rem;
                    return true;
                }
                ++pos;
            }
            if (pos > 0)
            {
                const size_t rem = rxLen - pos;
                if (rem > 0) memmove(rxBuf, rxBuf + pos, rem);
                rxLen = rem;
            }

            vTaskDelay(1);
        }
        return false;
    }

    inline bool SendDisplayBuffer(uint8_t id, const uint16_t pixels[64], uint32_t timeoutMs = 70)
    {
        uint8_t payload[128];
        for (int i = 0; i < 64; ++i)
        {
            payload[i * 2]     = static_cast<uint8_t>(pixels[i] & 0xFFu);
            payload[i * 2 + 1] = static_cast<uint8_t>((pixels[i] >> 8) & 0xFFu);
        }
        uint8_t reply[16];
        size_t replyLen = sizeof(reply);
        return SendAndWaitAck(id, chainmouth::kCmdRgbSetDisplayBuf, payload, sizeof(payload),
                              reply, &replyLen, timeoutMs);
    }

    inline bool ConfigurePanel(uint8_t id, uint8_t rotation, uint8_t brightnessPct)
    {
        uint8_t reply[16];
        size_t replyLen = sizeof(reply);

        const uint8_t modePayload[1] = {chainmouth::kRgbPixelMode};
        SendAndWaitAck(id, chainmouth::kCmdRgbSetMode, modePayload, 1, reply, &replyLen, 60);

        replyLen = sizeof(reply);
        const uint8_t rotPayload[2] = {static_cast<uint8_t>(rotation & 0x03u), chainmouth::kSaveFlashDisable};
        SendAndWaitAck(id, chainmouth::kCmdRgbSetRotation, rotPayload, 2, reply, &replyLen, 60);

        replyLen = sizeof(reply);
        const uint8_t brtPayload[2] = {brightnessPct, chainmouth::kSaveFlashDisable};
        SendAndWaitAck(id, chainmouth::kCmdRgbSetBrightness, brtPayload, 2, reply, &replyLen, 60);

        replyLen = sizeof(reply);
        return SendAndWaitAck(id, chainmouth::kCmdRgbClear, nullptr, 0, reply, &replyLen, 60);
    }

    inline void WorkerLoop(void *)
    {
        uint16_t localTop[64] = {};
        uint16_t localBottom[64] = {};
        uint16_t sentTop[64] = {};
        uint16_t sentBottom[64] = {};
        bool haveSentTop = false;
        bool haveSentBottom = false;
        uint8_t sentBrightness = 0xFF;
        uint32_t lastSeq = 0;

        for (;;)
        {
            xSemaphoreTake(frameSem, portMAX_DELAY);

            uint8_t targetBrightness = 0;
            uint32_t seq = 0;
            portENTER_CRITICAL(&mailboxMux);
            seq = pendingSeq;
            if (seq != lastSeq)
            {
                memcpy(localTop, pendingTop, sizeof(localTop));
                memcpy(localBottom, pendingBottom, sizeof(localBottom));
                targetBrightness = pendingBrightness;
            }
            portEXIT_CRITICAL(&mailboxMux);

            if (seq == lastSeq) continue;
            lastSeq = seq;

            if (targetBrightness != sentBrightness)
            {
                const uint8_t brtPayload[2] = {targetBrightness, chainmouth::kSaveFlashDisable};
                uint8_t reply[16];
                if (topDeviceId != 0)
                {
                    size_t rlen = sizeof(reply);
                    SendAndWaitAck(topDeviceId, chainmouth::kCmdRgbSetBrightness, brtPayload, 2, reply, &rlen, 40);
                }
                if (bottomDeviceId != 0)
                {
                    size_t rlen = sizeof(reply);
                    SendAndWaitAck(bottomDeviceId, chainmouth::kCmdRgbSetBrightness, brtPayload, 2, reply, &rlen, 40);
                }
                sentBrightness = targetBrightness;
            }

            if (topDeviceId != 0 && (!haveSentTop || memcmp(localTop, sentTop, sizeof(localTop)) != 0))
            {
                if (SendDisplayBuffer(topDeviceId, localTop, 70))
                {
                    memcpy(sentTop, localTop, sizeof(sentTop));
                    haveSentTop = true;
                }
            }

            if (bottomDeviceId != 0 && (!haveSentBottom || memcmp(localBottom, sentBottom, sizeof(localBottom)) != 0))
            {
                if (SendDisplayBuffer(bottomDeviceId, localBottom, 70))
                {
                    memcpy(sentBottom, localBottom, sizeof(sentBottom));
                    haveSentBottom = true;
                }
            }
        }
    }

    inline bool IsDetected() { return detected; }
    inline uint8_t GetPanelCount() { return panelCount; }

    // Probes GPIO38(RX)/GPIO39(TX) for M5Stack Chain RGB (U218) modules.
    // Pass pinsAvailable=false if M5UnitOLED already owns GPIO38/39 I2C.
    inline bool DetectAndBegin(bool pinsAvailable, uint8_t initialHub75Brightness = 105)
    {
#if !CHAIN_MOUTH_ENABLED
        (void)pinsAvailable;
        (void)initialHub75Brightness;
        return false;
#else
        detected = false;
        panelCount = 0;
        topDeviceId = 0;
        bottomDeviceId = 0;

        if (!pinsAvailable)
        {
            Serial.println("[CHAIN] Skipped U218 probe (GPIO38/39 in use by M5UnitOLED)");
            return false;
        }

        Serial1.setRxBufferSize(512);
        Serial1.setTxBufferSize(512);
        Serial1.begin(CHAIN_MOUTH_BAUD, SERIAL_8N1, CHAIN_MOUTH_RX_PIN, CHAIN_MOUTH_TX_PIN);
        delay(20);
        DrainRx();

        // Quick 3-try heartbeat (~105 ms max when disconnected)
        bool alive = false;
        uint8_t reply[32];
        for (int attempt = 0; attempt < 3 && !alive; ++attempt)
        {
            size_t rlen = sizeof(reply);
            alive = SendAndWaitAck(chainmouth::kBroadcastId, chainmouth::kCmdHeartbeat,
                                   nullptr, 0, reply, &rlen, 35);
        }

        if (!alive)
        {
            Serial1.end();
            Serial.printf("[CHAIN] No M5Chain device detected on RX=%d TX=%d\n",
                          CHAIN_MOUTH_RX_PIN, CHAIN_MOUTH_TX_PIN);
            return false;
        }

        // Enumerate chain device count
        const uint8_t enumArg[1] = {0x00};
        size_t enumLen = sizeof(reply);
        uint8_t totalDevices = 0;
        if (SendAndWaitAck(chainmouth::kBroadcastId, chainmouth::kCmdEnum,
                           enumArg, 1, reply, &enumLen, 100) &&
            enumLen >= 10)
        {
            totalDevices = reply[6];
        }

        uint8_t rgbIds[2] = {0, 0};
        uint8_t rgbFound = 0;
        for (uint8_t id = 1; id <= totalDevices && rgbFound < 2; ++id)
        {
            size_t tlen = sizeof(reply);
            if (SendAndWaitAck(id, chainmouth::kCmdGetDeviceType, nullptr, 0, reply, &tlen, 80) &&
                tlen >= 11)
            {
                const uint16_t devType = static_cast<uint16_t>(reply[6]) |
                                         (static_cast<uint16_t>(reply[7]) << 8);
                if (devType == chainmouth::kDeviceTypeChainRgb)
                {
                    rgbIds[rgbFound++] = id;
                }
            }
        }

        if (rgbFound == 0)
        {
            Serial1.end();
            Serial.printf("[CHAIN] Bus responded (%u device(s)), but no U218 Chain RGB (0x000E) found\n",
                          static_cast<unsigned>(totalDevices));
            return false;
        }

        const uint8_t initPct = chainmouth::MapBrightnessToPercent(initialHub75Brightness,
                                                                   CHAIN_MOUTH_MAX_BRIGHTNESS);
        pendingBrightness = initPct;

        if (rgbFound == 1)
        {
            // Single 8x8 fallback: drive the lower mouth rows (gy=7..0).
            topDeviceId = 0;
            bottomDeviceId = rgbIds[0];
            ConfigurePanel(bottomDeviceId, CHAIN_MOUTH_ROTATION, initPct);
        }
        else
        {
#if CHAIN_MOUTH_TOP_ID_FIRST
            topDeviceId = rgbIds[0];
            bottomDeviceId = rgbIds[1];
#else
            topDeviceId = rgbIds[1];
            bottomDeviceId = rgbIds[0];
#endif
            ConfigurePanel(topDeviceId, CHAIN_MOUTH_ROTATION, initPct);
            ConfigurePanel(bottomDeviceId, CHAIN_MOUTH_ROTATION, initPct);
        }

        panelCount = rgbFound;
        detected = true;
        Serial.printf("[CHAIN] Detected %u M5Chain U218 RGB matrix(es) on RX=%d TX=%d (topID=%u bottomID=%u rot=%d maxBrt=%d%%)\n",
                      static_cast<unsigned>(panelCount),
                      CHAIN_MOUTH_RX_PIN, CHAIN_MOUTH_TX_PIN,
                      static_cast<unsigned>(topDeviceId),
                      static_cast<unsigned>(bottomDeviceId),
                      CHAIN_MOUTH_ROTATION,
                      CHAIN_MOUTH_MAX_BRIGHTNESS);
        return true;
#endif
    }

    // Launches the async UART sender task (call after BLE init so BLE keeps full
    // contiguous internal DRAM headroom). No-op when no U218 was detected.
    inline void StartTask()
    {
#if CHAIN_MOUTH_ENABLED
        if (!detected || taskStarted) return;
        frameSem = xSemaphoreCreateBinary();
        if (!frameSem)
        {
            Serial.println("[CHAIN] Failed to create frame semaphore; U218 bridge disabled");
            detected = false;
            return;
        }
        if (xTaskCreatePinnedToCore(WorkerLoop, "ChainMouth", 3072, nullptr, 0, &workerTask, 0) == pdPASS)
        {
            taskStarted = true;
            Serial.println("[CHAIN] Background U218 mouth task started on core 0");
        }
        else
        {
            Serial.println("[CHAIN] Failed to create ChainMouth task; U218 bridge disabled");
            vSemaphoreDelete(frameSem);
            frameSem = nullptr;
            detected = false;
        }
#endif
    }

    // Non-blocking frame handoff from the main render loop (< 20 us).
    inline void SubmitFrame(const uint8_t *rgb888, uint8_t hub75Brightness, bool mediaMode)
    {
#if CHAIN_MOUTH_ENABLED
        if (!detected || !taskStarted || !rgb888) return;

        uint16_t top[64];
        uint16_t bottom[64];
        chainmouth::BuildBridgeFrames(rgb888, mediaMode, CHAIN_MOUTH_Y_OFFSET, top, bottom);
        const uint8_t brtPct = chainmouth::MapBrightnessToPercent(hub75Brightness,
                                                                  CHAIN_MOUTH_MAX_BRIGHTNESS);

        portENTER_CRITICAL(&mailboxMux);
        memcpy(pendingTop, top, sizeof(pendingTop));
        memcpy(pendingBottom, bottom, sizeof(pendingBottom));
        pendingBrightness = brtPct;
        ++pendingSeq;
        portEXIT_CRITICAL(&mailboxMux);

        xSemaphoreGive(frameSem);
#else
        (void)rgb888;
        (void)hub75Brightness;
        (void)mediaMode;
#endif
    }
}
