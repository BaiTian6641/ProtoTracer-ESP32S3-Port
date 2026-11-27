#include <cassert>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>
#include "../src/Controls/DeviceRegistrationScreen.h"
#include "../src/Controls/StatusLedPolicy.h"

int main()
{
    oledcare::Policy policy;
    policy.Begin(100);
    assert(policy.Evaluate(60099).contrast == 96);
    assert(policy.Evaluate(60100).contrast == 24);
    assert(policy.Evaluate(300099).asleep == false);
    assert(policy.Evaluate(300100).asleep == true);
    policy.Activity(300200);
    assert(!policy.Evaluate(300200).asleep);
    policy.Begin(0xffff0000);
    assert(policy.Evaluate(uint32_t(0xffff0000u + 60000u)).contrast == 24);
    assert(policy.Evaluate(uint32_t(0xffff0000u + 300000u)).asleep);
    policy.SetRegistration(true, 0);
    assert(policy.Evaluate(89999).contrast == 255);
    assert(policy.Evaluate(90000).contrast == 64);
    assert(policy.Evaluate(300000).contrast == 32);
    assert(!policy.Evaluate(3600000).asleep);
    policy.Activity(3600000);
    assert(policy.Evaluate(3600000).contrast == 255);

    M5GFX panel;
    OledCare::Configure(&panel, true, 0);
    OledCare::Poll(0);
    assert(panel.commands.size() == 2 && panel.commands[0] == 0x81 && panel.commands[1] == 96);
    for (int i = 1; i < 100; ++i) OledCare::Poll(i);
    assert(panel.commands.size() == 2 && panel.sleepWrites == 1);
    OledCare::Poll(300000);
    assert(panel.asleep);
    OledCare::TakeRedraw();
    OledCare::RequestWake();
    OledCare::Poll(300001);
    assert(!panel.asleep && OledCare::TakeRedraw());
    OledCare::Configure(&panel, false, 0);
    const auto writes = panel.commands.size();
    const auto sleepWrites = panel.sleepWrites;
    OledCare::Poll(300000);
    assert(panel.commands.size() == writes && panel.sleepWrites == sleepWrites);

    // UnitOLED full-brightness policy: contrast stays 255 while awake, still sleeps at 5 min and wakes to 255.
    OledCare::Configure(&panel, true, 0, 255, 255);
    OledCare::Poll(0);
    assert(panel.commands.size() >= 2 &&
           panel.commands[panel.commands.size() - 2] == 0x81 &&
           panel.commands[panel.commands.size() - 1] == 255);
    const auto unitOledWrites = panel.commands.size();
    OledCare::Poll(60000);
    assert(!panel.asleep && panel.commands.size() == unitOledWrites); // no dim-down write at 60s
    OledCare::Poll(300000);
    assert(panel.asleep);
    OledCare::RequestWake();
    OledCare::Poll(300001);
    assert(!panel.asleep &&
           panel.commands[panel.commands.size() - 2] == 0x81 &&
           panel.commands[panel.commands.size() - 1] == 255);

    // StatusLedPolicy: full-brightness default green, startup/error states, events, priority, rollover.
    {
        using namespace statusled;
        Policy led;
        led.Begin(1000);
        assert((led.Evaluate(1000) == Rgb{255, 255, 255})); // Booting: solid white

        // Every blinking/breathing state starts visibly bright at elapsed == 0.
        for (State s : {State::WifiConnecting, State::WifiPortal, State::Syncing,
                        State::FirmwareUpdating, State::OtaPortal,
                        State::RegistrationError, State::DisplayError})
        {
            led.SetState(s, 2000);
            const Rgb c0 = led.Evaluate(2000);
            assert(c0.r > 0 || c0.g > 0 || c0.b > 0);
        }

        // Default Ready state is full-brightness solid Green.
        led.SetState(State::Ready, 5000);
        assert((led.Evaluate(5000) == Rgb{0, 255, 0}));
        assert((led.Evaluate(9000) == Rgb{0, 255, 0}));

        // BLE connected keeps Green baseline with periodic Blue blip at 3300..3499ms.
        led.SetBleConnected(true);
        assert((led.Evaluate(5000) == Rgb{0, 255, 0}));
        assert((led.Evaluate(8350) == Rgb{0, 140, 255}));
        assert((led.Evaluate(8550) == Rgb{0, 255, 0}));

        // Media active uses Violet blip over Green baseline.
        led.SetMediaActive(true);
        assert((led.Evaluate(8350) == Rgb{180, 0, 255}));
        led.SetMediaActive(false);
        led.SetBleConnected(false);

        // Event flash + priority (VoiceOff > CommandAck) + return to Green.
        led.TriggerEvent(Event::VoiceOff, 10000);
        led.TriggerEvent(Event::CommandAck, 10010); // lower priority ignored while VoiceOff active
        assert((led.Evaluate(10050) == Rgb{255, 120, 0}));
        assert((led.Evaluate(10300) == Rgb{0, 255, 0})); // expired -> back to Green

        // Boop flash -> return to Green.
        led.TriggerEvent(Event::Boop, 11000);
        assert((led.Evaluate(11050) == Rgb{255, 235, 120}));
        assert((led.Evaluate(11300) == Rgb{0, 255, 0}));

        // Button hold shows Magenta in Ready, but never masks DisplayError.
        led.SetButtonHeld(true);
        assert((led.Evaluate(12000) == Rgb{255, 0, 255}));
        led.SetState(State::DisplayError, 12000);
        assert((led.Evaluate(12000) == Rgb{255, 0, 0}));
        assert((led.Evaluate(12150) == Rgb{0, 0, 0})); // off gap between double-blink pulses
        assert((led.Evaluate(12260) == Rgb{255, 0, 0})); // second pulse
        led.SetButtonHeld(false);

        // Rollover safety across UINT32_MAX.
        led.SetState(State::Ready, 0xFFFFFFF0u);
        led.TriggerEvent(Event::Boop, 0xFFFFFFF0u);
        assert((led.Evaluate(0x00000020u) == Rgb{255, 235, 120}));
        assert((led.Evaluate(0x00000200u) == Rgb{0, 255, 0}));

        // Expression -> LED color mapping (Default stays Green, semantic colors + fallback).
        assert((ExpressionColor("Default", 0) == Rgb{0, 255, 0}));
        assert((ExpressionColor("DefaultHideMouth", 1) == Rgb{0, 255, 0}));
        assert((ExpressionColor("Angry", 7) == Rgb{255, 0, 0}));
        assert((ExpressionColor("Heart", 2) == Rgb{255, 0, 140}));
        assert((ExpressionColor("Sad", 8) == Rgb{0, 80, 255}));
        assert((ExpressionColor("Happy", 6) == Rgb{255, 220, 0}));
        assert((ExpressionColor("Surprised", 9) == Rgb{255, 130, 0}));
        assert((ExpressionColor("UwU", 4) == Rgb{170, 0, 255}));
        assert((ExpressionColor("Zzz", 11) == Rgb{70, 40, 255}));
        assert((ExpressionColor("CustomFaceX", 0) == Rgb{0, 255, 0}));
        assert((ExpressionColor("CustomFaceX", 3) != Rgb{0, 255, 0}));

        // Expression color drives Ready steady glow; BLE/Media blips auto-contrast.
        led.SetState(State::Booting, 19999);
        led.SetState(State::Ready, 20000);
        led.SetReadyColor(ExpressionColor("Angry", 7));
        assert((led.Evaluate(20000) == Rgb{255, 0, 0}));
        led.SetReadyColor(ExpressionColor("Sad", 8));
        led.SetBleConnected(true);
        assert((led.Evaluate(20000) == Rgb{0, 80, 255}));
        assert((led.Evaluate(23350) == Rgb{160, 240, 255})); // contrasting light blue-cyan blip
        led.SetReadyColor(ExpressionColor("UwU", 4));
        led.SetMediaActive(true);
        assert((led.Evaluate(23350) == Rgb{255, 255, 255})); // contrasting white blip over violet
    }

    assert(lgfx_qrcode_getBufferSize(2) <= 128);
    OledCare::Configure(&panel, true, 0);
    OledCare::SetRegistration(true, 0);
    const String password("Factory#1229#25");
    panel.setTextSize(2);
    for (const String& testPassword : {password, String(63, 'X')})
    {
        ShowDeviceRegistrationScreen(&panel, String("0123456789abcdef0123456789abcdef"), testPassword);
        std::string reconstructed;
        for (size_t line = 1; line < panel.drawnStrings.size(); ++line) reconstructed += panel.drawnStrings[line];
        assert(reconstructed == testPassword);
        assert(panel.style.size_x == 2 && panel.style.size_y == 2);
        assert(panel.getFont() == &fonts::Font0);
    }
    unsigned long long random = 0x123456781234abcdULL;
    std::ofstream ids("build/registration-check/ids.txt");
    for (int fixture = 0; fixture < 32; ++fixture)
    {
        std::ostringstream id;
        id << std::hex << std::setfill('0');
        for (int part = 0; part < 4; ++part)
        {
            random ^= random << 13;
            random ^= random >> 7;
            random ^= random << 17;
            id << std::setw(8) << uint32_t(random);
        }
        if (fixture == 0) id.str("0123456789abcdef0123456789abcdef");
        if (fixture == 1) id.str("24ec4a07fda800000000000000000000");
        if (fixture == 2) id.str("ffffffffffffffffffffffffffffffff");
        ids << id.str() << '\n';
        for (int phase = 0; phase < 9; ++phase)
        {
            OledCare::Poll(phase * 30000);
            ShowDeviceRegistrationScreen(&panel, String(id.str().c_str()), password);
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 128; ++x)
                    if (panel.pixels[y * 128 + x]) assert(x >= 4 && x < 124 && y >= 11 && y < 53);
            const auto path = "build/registration-check/qr_" + std::to_string(fixture) + "_" + std::to_string(phase) + ".pgm";
            std::ofstream image(path, std::ios::binary);
            image << "P5\n128 64\n255\n";
            image.write(reinterpret_cast<const char*>(panel.pixels.data()), panel.pixels.size());
        }
    }
    puts("PASS: OLED timing, wraparound, sleep/wake, idle I2C, LCD isolation; 288 QR fixtures exported");
}
