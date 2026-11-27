#pragma once

#include <Adafruit_NeoPixel.h>
#include <Arduino.h>
#include <atomic>
#include "StatusLedPolicy.h"

// Thread-safe single-NeoPixel status indicator controller.
//
// Core 0 (AnimationTask / BackgroundDownloadTask) and BLE callback tasks may
// safely call SetState(), SetBleConnected(), SetMediaActive(), SetButtonHeld(),
// and TriggerEvent() — they only touch lock-free atomics.
//
// All Adafruit_NeoPixel hardware writes happen exclusively on the application
// core via Begin(), SetStateImmediate(), Update(), and RunFactoryBlink(), and
// NeoPixel::show() is suppressed whenever the rendered RGB value is unchanged.
namespace StatusLed
{
    using State = statusled::State;
    using Event = statusled::Event;
    using Rgb   = statusled::Rgb;

    inline Adafruit_NeoPixel *strip = nullptr;
    inline statusled::Policy policy;
    inline Rgb lastRendered{0, 0, 0};
    inline bool hasRendered = false;

    inline std::atomic<uint8_t> desiredState{static_cast<uint8_t>(State::Booting)};
    inline std::atomic<uint8_t> pendingEvent{static_cast<uint8_t>(Event::None)};
    inline std::atomic<uint32_t> desiredReadyRgb{0x0000FF00u}; // Default: Green (0, 255, 0)
    inline std::atomic<bool> flagBleConnected{false};
    inline std::atomic<bool> flagMediaActive{false};
    inline std::atomic<bool> flagButtonHeld{false};

    inline uint32_t PackRgb(Rgb c)
    {
        return (static_cast<uint32_t>(c.r) << 16) |
               (static_cast<uint32_t>(c.g) << 8) |
               static_cast<uint32_t>(c.b);
    }

    inline Rgb UnpackRgb(uint32_t packed)
    {
        return Rgb{
            static_cast<uint8_t>((packed >> 16) & 0xFFu),
            static_cast<uint8_t>((packed >> 8) & 0xFFu),
            static_cast<uint8_t>(packed & 0xFFu)
        };
    }

    inline void ApplyRaw(Rgb color)
    {
        if (!strip) return;
        if (hasRendered && color == lastRendered) return;
        strip->setPixelColor(0, strip->Color(color.r, color.g, color.b));
        strip->show();
        lastRendered = color;
        hasRendered = true;
    }

    inline void Begin(Adafruit_NeoPixel *led, uint32_t now)
    {
        strip = led;
        hasRendered = false;
        desiredState.store(static_cast<uint8_t>(State::Booting), std::memory_order_relaxed);
        pendingEvent.store(static_cast<uint8_t>(Event::None), std::memory_order_relaxed);
        desiredReadyRgb.store(PackRgb(Rgb{0, 255, 0}), std::memory_order_relaxed);
        flagBleConnected.store(false, std::memory_order_relaxed);
        flagMediaActive.store(false, std::memory_order_relaxed);
        flagButtonHeld.store(false, std::memory_order_relaxed);
        policy.Begin(now);

        if (strip)
        {
            strip->begin();
            strip->setBrightness(255); // Full brightness for in-head visibility
            strip->clear();
            ApplyRaw(policy.Evaluate(now));
        }
    }

    // Safe to call from any FreeRTOS task or BLE callback.
    inline void SetState(State state)
    {
        desiredState.store(static_cast<uint8_t>(state), std::memory_order_relaxed);
    }

    inline void SetBleConnected(bool connected)
    {
        flagBleConnected.store(connected, std::memory_order_relaxed);
    }

    inline void SetMediaActive(bool active)
    {
        flagMediaActive.store(active, std::memory_order_relaxed);
    }

    inline void SetButtonHeld(bool held)
    {
        flagButtonHeld.store(held, std::memory_order_relaxed);
    }

    // Safe to call from Core 0 AnimationTask when the active expression changes.
    inline void SetExpressionColor(Rgb color)
    {
        desiredReadyRgb.store(PackRgb(color), std::memory_order_relaxed);
    }

    // Safe to call from any task or BLE callback; keeps highest-priority pending event.
    inline void TriggerEvent(Event ev)
    {
        const uint8_t nextVal = static_cast<uint8_t>(ev);
        const uint8_t nextPri = statusled::EventPriority(ev);
        if (nextPri == 0) return;

        uint8_t cur = pendingEvent.load(std::memory_order_relaxed);
        while (true)
        {
            const uint8_t curPri = statusled::EventPriority(static_cast<Event>(cur));
            if (curPri > nextPri) return;
            if (pendingEvent.compare_exchange_weak(cur, nextVal, std::memory_order_relaxed))
            {
                return;
            }
        }
    }

    // Call on the main application task (Core 1) to advance animations and flush changes.
    inline void Update(uint32_t now)
    {
        if (!strip) return;

        const State target = static_cast<State>(desiredState.load(std::memory_order_relaxed));
        policy.SetState(target, now);
        policy.SetBleConnected(flagBleConnected.load(std::memory_order_relaxed));
        policy.SetMediaActive(flagMediaActive.load(std::memory_order_relaxed));
        policy.SetButtonHeld(flagButtonHeld.load(std::memory_order_relaxed));
        policy.SetReadyColor(UnpackRgb(desiredReadyRgb.load(std::memory_order_relaxed)));

        const uint8_t evRaw = pendingEvent.exchange(static_cast<uint8_t>(Event::None),
                                                    std::memory_order_relaxed);
        if (evRaw != static_cast<uint8_t>(Event::None))
        {
            policy.TriggerEvent(static_cast<Event>(evRaw), now);
        }

        ApplyRaw(policy.Evaluate(now));
    }

    // Main-task convenience: switch state and immediately paint its t=0 bright frame
    // before entering a blocking startup/network operation.
    inline void SetStateImmediate(State state, uint32_t now)
    {
        SetState(state);
        Update(now);
    }

    // One-time factory verification blink (full-brightness alternating Red/Blue),
    // then restores the active status indicator at full brightness.
    inline void RunFactoryBlink(uint32_t now)
    {
        if (!strip) return;
        strip->setBrightness(255);
        for (int i = 0; i < 6; ++i)
        {
            ApplyRaw((i % 2 == 0) ? Rgb{255, 0, 0} : Rgb{0, 0, 255});
            delay(300);
            yield();
        }
        hasRendered = false;
        Update(millis() ? millis() : now);
    }
}
