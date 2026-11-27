#pragma once

#include <cstdint>

namespace statusled
{
    struct Rgb
    {
        uint8_t r = 0;
        uint8_t g = 0;
        uint8_t b = 0;

        bool operator==(const Rgb &other) const
        {
            return r == other.r && g == other.g && b == other.b;
        }
        bool operator!=(const Rgb &other) const
        {
            return !(*this == other);
        }
    };

    enum class State : uint8_t
    {
        Booting = 0,          // Solid white: early boot, HUB75 test, asset load
        WifiConnecting,       // Yellow slow blink: connecting Wi-Fi / waiting setup window
        WifiPortal,           // Amber-orange double-blink: NetWizard captive portal active
        Syncing,              // Cyan breathe: downloading/syncing config, face, animation, FW check
        FirmwareUpdating,     // Blue rapid pulse: active OTA firmware flash write
        Ready,                // DEFAULT: solid full-brightness green (optional subtle BLE/media blip)
        OtaPortal,            // Magenta breathe: wireless OTA AP mode active
        RegistrationError,    // Red slow blink: missing required assets / offline registration hold
        DisplayError          // Red fast double-blink: HUB75 DMA driver failed to initialize
    };

    enum class Event : uint8_t
    {
        None = 0,
        CommandAck,           // Quick cyan blink: BLE/remote command applied
        Boop,                 // Warm gold-white flash: boop proximity trigger
        VoiceOn,              // Mint-white flash: lip-sync enabled
        VoiceOff,             // Orange flash: lip-sync muted
        BleConnected,         // Blue double-flash: remote connected
        BleDisconnected,      // Orange-red double-flash: remote disconnected
        SensorWarning         // Red-orange triple-flash: gesture I2C bus recovery
    };

    inline uint8_t EventPriority(Event ev)
    {
        switch (ev)
        {
        case Event::None:            return 0;
        case Event::CommandAck:      return 1;
        case Event::Boop:            return 2;
        case Event::VoiceOn:
        case Event::VoiceOff:        return 3;
        case Event::BleConnected:
        case Event::BleDisconnected: return 4;
        case Event::SensorWarning:   return 5;
        default:                     return 0;
        }
    }

    inline uint32_t EventDurationMs(Event ev)
    {
        switch (ev)
        {
        case Event::CommandAck:      return 150;
        case Event::Boop:            return 240;
        case Event::VoiceOn:
        case Event::VoiceOff:        return 260;
        case Event::BleConnected:
        case Event::BleDisconnected: return 460;
        case Event::SensorWarning:   return 540;
        case Event::None:
        default:                     return 0;
        }
    }

    inline char ToLowerAscii(char c)
    {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }

    inline bool ContainsIgnoreCase(const char *haystack, const char *needle)
    {
        if (!haystack || !needle || !*needle) return false;
        for (const char *h = haystack; *h; ++h)
        {
            const char *a = h;
            const char *b = needle;
            while (*a && *b && ToLowerAscii(*a) == ToLowerAscii(*b))
            {
                ++a;
                ++b;
            }
            if (!*b) return true;
        }
        return false;
    }

    // Maps an expression name (and fallback index) to a vivid full-brightness
    // in-head indicator color. Default expressions always resolve to Green (0,255,0).
    inline Rgb ExpressionColor(const char *name, uint8_t index = 0)
    {
        if (!name || !*name) return Rgb{0, 255, 0};

        if (ContainsIgnoreCase(name, "default"))       return Rgb{0, 255, 0};
        if (ContainsIgnoreCase(name, "angry") ||
            ContainsIgnoreCase(name, "anger") ||
            ContainsIgnoreCase(name, "mad") ||
            ContainsIgnoreCase(name, "rage"))          return Rgb{255, 0, 0};
        if (ContainsIgnoreCase(name, "heart") ||
            ContainsIgnoreCase(name, "love"))          return Rgb{255, 0, 140};
        if (ContainsIgnoreCase(name, "shy") ||
            ContainsIgnoreCase(name, "blush"))         return Rgb{255, 70, 180};
        if (ContainsIgnoreCase(name, "sad") ||
            ContainsIgnoreCase(name, "frown") ||
            ContainsIgnoreCase(name, "cry"))           return Rgb{0, 80, 255};
        if (ContainsIgnoreCase(name, "happy") ||
            ContainsIgnoreCase(name, "smile") ||
            ContainsIgnoreCase(name, "joy"))           return Rgb{255, 220, 0};
        if (ContainsIgnoreCase(name, "surpris") ||
            ContainsIgnoreCase(name, "shock"))         return Rgb{255, 130, 0};
        if (ContainsIgnoreCase(name, "exclam") ||
            ContainsIgnoreCase(name, "alert"))         return Rgb{255, 70, 0};
        if (ContainsIgnoreCase(name, "doubt") ||
            ContainsIgnoreCase(name, "suspic"))        return Rgb{255, 175, 0};
        if (ContainsIgnoreCase(name, "question"))      return Rgb{255, 200, 40};
        if (ContainsIgnoreCase(name, "uwu") ||
            ContainsIgnoreCase(name, "owo") ||
            ContainsIgnoreCase(name, "cute"))          return Rgb{170, 0, 255};
        if (ContainsIgnoreCase(name, "xwx") ||
            ContainsIgnoreCase(name, "dead") ||
            ContainsIgnoreCase(name, "dizzy") ||
            ContainsIgnoreCase(name, "error"))         return Rgb{255, 0, 45};
        if (ContainsIgnoreCase(name, "zzz") ||
            ContainsIgnoreCase(name, "sleep"))         return Rgb{70, 40, 255};
        if (ContainsIgnoreCase(name, "nonword") ||
            ContainsIgnoreCase(name, "flat") ||
            ContainsIgnoreCase(name, "neutral"))       return Rgb{0, 230, 200};
        if (ContainsIgnoreCase(name, "squareeye") ||
            ContainsIgnoreCase(name, "roundeye"))      return Rgb{0, 200, 255};
        if (ContainsIgnoreCase(name, "tones") ||
            ContainsIgnoreCase(name, "arrow"))         return Rgb{0, 255, 165};
        if (ContainsIgnoreCase(name, "spectrum") ||
            ContainsIgnoreCase(name, "rainbow"))       return Rgb{190, 255, 255};

        if (index == 0) return Rgb{0, 255, 0};
        static constexpr Rgb kFallbackPalette[8] = {
            Rgb{0, 220, 255},
            Rgb{255, 140, 0},
            Rgb{180, 0, 255},
            Rgb{255, 220, 0},
            Rgb{255, 0, 140},
            Rgb{0, 100, 255},
            Rgb{255, 50, 0},
            Rgb{0, 255, 170}
        };
        return kFallbackPalette[(index - 1) % 8];
    }

    // Pure deterministic single-LED status policy.
    // All timing uses unsigned deltas so patterns survive millis() wraparound.
    // Every blinking/breathing state starts bright at elapsed == 0 so blocking
    // startup calls still leave a clear visible state color on the LED.
    class Policy
    {
    public:
        void Begin(uint32_t now)
        {
            state = State::Booting;
            stateEpoch = now;
            activeEvent = Event::None;
            eventEpoch = now;
            bleConnected = false;
            mediaActive = false;
            buttonHeld = false;
            readyColor = Rgb{0, 255, 0};
        }

        void SetReadyColor(Rgb color) { readyColor = color; }
        Rgb GetReadyColor() const { return readyColor; }

        void SetState(State next, uint32_t now)
        {
            if (state != next)
            {
                state = next;
                stateEpoch = now;
                if (next != State::Ready)
                {
                    activeEvent = Event::None;
                }
            }
        }

        State GetState() const { return state; }

        void SetBleConnected(bool connected) { bleConnected = connected; }
        void SetMediaActive(bool active) { mediaActive = active; }
        void SetButtonHeld(bool held) { buttonHeld = held; }

        void TriggerEvent(Event ev, uint32_t now)
        {
            if (ev == Event::None) return;
            const bool activeStillRunning = (activeEvent != Event::None) &&
                                            ((now - eventEpoch) < EventDurationMs(activeEvent));
            if (activeStillRunning && EventPriority(ev) < EventPriority(activeEvent))
            {
                return;
            }
            activeEvent = ev;
            eventEpoch = now;
        }

        Rgb Evaluate(uint32_t now)
        {
            const uint32_t stateElapsed = now - stateEpoch;

            // 1. Critical / blocking system states always take precedence.
            switch (state)
            {
            case State::DisplayError:
                return DoubleBlink(stateElapsed, 1000, 120, 120) ? Rgb{255, 0, 0} : Rgb{0, 0, 0};

            case State::RegistrationError:
                return (stateElapsed % 1000) < 350 ? Rgb{255, 0, 0} : Rgb{0, 0, 0};

            case State::FirmwareUpdating:
                return (stateElapsed % 300) < 150 ? Rgb{0, 140, 255} : Rgb{0, 20, 45};

            case State::OtaPortal:
                return Breath(Rgb{255, 0, 255}, stateElapsed, 1600, 25);

            default:
                break;
            }

            // 2. Immediate tactile/visual confirmation while holding OTA_BTN.
            if (buttonHeld)
            {
                return Rgb{255, 0, 255};
            }

            // 3. Startup and network lifecycle states.
            switch (state)
            {
            case State::WifiPortal:
                return DoubleBlink(stateElapsed, 1400, 180, 140) ? Rgb{255, 110, 0} : Rgb{0, 0, 0};

            case State::WifiConnecting:
                return (stateElapsed % 900) < 450 ? Rgb{255, 180, 0} : Rgb{0, 0, 0};

            case State::Syncing:
                return Breath(Rgb{0, 220, 255}, stateElapsed, 1400, 25);

            case State::Booting:
                return Rgb{255, 255, 255};

            case State::Ready:
            default:
                break;
            }

            // 4. One-shot interactive event overlays during Ready state.
            if (activeEvent != Event::None)
            {
                const uint32_t evElapsed = now - eventEpoch;
                const uint32_t evDuration = EventDurationMs(activeEvent);
                if (evElapsed < evDuration)
                {
                    return EvaluateEvent(activeEvent, evElapsed);
                }
                activeEvent = Event::None;
            }

            // 5. Normal running state: active expression color (Default = full-brightness Green).
            // Subtle 200ms heartbeat blip every 3.5s signals active BLE or media mode
            // with automatic contrast against blue/violet expression colors.
            if (mediaActive || bleConnected)
            {
                const uint32_t phase = stateElapsed % 3500;
                if (phase >= 3300)
                {
                    if (mediaActive)
                    {
                        const bool alreadyViolet = readyColor.r > 120 && readyColor.b > 120 && readyColor.g < 80;
                        return alreadyViolet ? Rgb{255, 255, 255} : Rgb{180, 0, 255};
                    }
                    const bool alreadyBlue = readyColor.b > 180 && readyColor.r < 100 && readyColor.g < 160;
                    return alreadyBlue ? Rgb{160, 240, 255} : Rgb{0, 140, 255};
                }
            }

            return readyColor;
        }

    private:
        static bool DoubleBlink(uint32_t elapsed, uint32_t periodMs, uint32_t onMs, uint32_t gapMs)
        {
            const uint32_t phase = elapsed % periodMs;
            return (phase < onMs) || (phase >= (onMs + gapMs) && phase < (2 * onMs + gapMs));
        }

        static Rgb Breath(Rgb base, uint32_t elapsed, uint32_t periodMs, uint8_t minPct)
        {
            // Quantize to 32ms ticks (~31 Hz max) to keep LED output smooth without
            // excessive RMT refresh traffic. Starts at 100% peak at elapsed == 0.
            const uint32_t q = elapsed & ~31u;
            const uint32_t phase = q % periodMs;
            const uint32_t half = periodMs / 2;
            const uint32_t distFromPeak = (phase <= half) ? phase : (periodMs - phase);
            const uint32_t norm = half - distFromPeak;
            const uint32_t pct = minPct + ((100u - minPct) * norm) / half;
            return Rgb{
                static_cast<uint8_t>((static_cast<uint32_t>(base.r) * pct) / 100u),
                static_cast<uint8_t>((static_cast<uint32_t>(base.g) * pct) / 100u),
                static_cast<uint8_t>((static_cast<uint32_t>(base.b) * pct) / 100u)
            };
        }

        static Rgb EvaluateEvent(Event ev, uint32_t elapsed)
        {
            switch (ev)
            {
            case Event::CommandAck:
                return Rgb{0, 255, 220};

            case Event::Boop:
                return Rgb{255, 235, 120};

            case Event::VoiceOn:
                return Rgb{160, 255, 190};

            case Event::VoiceOff:
                return Rgb{255, 120, 0};

            case Event::BleConnected:
                return DoubleBlink(elapsed, 460, 130, 100) ? Rgb{0, 140, 255} : Rgb{0, 0, 0};

            case Event::BleDisconnected:
                return DoubleBlink(elapsed, 460, 130, 100) ? Rgb{255, 70, 0} : Rgb{0, 0, 0};

            case Event::SensorWarning:
                return ((elapsed / 90) % 2 == 0) ? Rgb{255, 40, 0} : Rgb{0, 0, 0};

            case Event::None:
            default:
                return Rgb{0, 255, 0};
            }
        }

        State state = State::Booting;
        uint32_t stateEpoch = 0;
        Event activeEvent = Event::None;
        uint32_t eventEpoch = 0;
        bool bleConnected = false;
        bool mediaActive = false;
        bool buttonHeld = false;
        Rgb readyColor{0, 255, 0};
    };
}
