#include <cassert>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>
#include "../src/Controls/DeviceRegistrationScreen.h"
#include "../src/Controls/StatusLedPolicy.h"
#include "../src/Controls/ChainMouthPolicy.h"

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

    // ChainMouthPolicy: M5Stack U218 UART framing, brightness mapping, and 8x16 front-mouth bridge.
    {
        using namespace chainmouth;
        uint8_t pkt[160] = {};

        // Heartbeat packet exact bytes: AA 55 03 00 FF FD FC 55 AA
        const size_t hbLen = BuildPacket(kBroadcastId, kCmdHeartbeat, nullptr, 0, pkt, sizeof(pkt));
        assert(hbLen == 9);
        assert(pkt[0] == 0xAA && pkt[1] == 0x55 && pkt[2] == 0x03 && pkt[3] == 0x00);
        assert(pkt[4] == 0xFF && pkt[5] == 0xFD && pkt[6] == 0xFC && pkt[7] == 0x55 && pkt[8] == 0xAA);
        assert(ValidatePacket(pkt, hbLen));
        pkt[6] ^= 0x01; // corrupt CRC
        assert(!ValidatePacket(pkt, hbLen));

        // 64-pixel RGB565 buffer packet (128B payload -> 137B total)
        uint8_t payload[128] = {};
        payload[0] = 0xE0; payload[1] = 0x07; // 0x07E0 green LE
        const size_t bufLen = BuildPacket(1, kCmdRgbSetDisplayBuf, payload, sizeof(payload), pkt, sizeof(pkt));
        assert(bufLen == 137);
        assert(pkt[2] == 0x83 && pkt[3] == 0x00); // cmdSize = 128 + 3 = 131
        assert(ValidatePacket(pkt, bufLen));

        // RGB565 and brightness scaling (full 0..100%)
        assert(ToRgb565(255, 0, 0) == 0xF800);
        assert(ToRgb565(0, 255, 0) == 0x07E0);
        assert(ToRgb565(0, 0, 255) == 0x001F);
        assert(MapBrightnessToPercent(0, 100) == 0);
        assert(MapBrightnessToPercent(128, 100) == 50);
        assert(MapBrightnessToPercent(255, 100) == 100);

        // Synthetic 64x32 HUB75 buffer: mouth ends at frontX=48 (gy=6 tip, gy=4 edge), nose at gy=15.
        static uint8_t hub75[64 * 32 * 3];
        std::memset(hub75, 0, sizeof(hub75));
        auto setPx = [](int gx, int gy, uint8_t r, uint8_t g, uint8_t b) {
            uint8_t *p = hub75 + (gy * 64 + gx) * 3;
            p[0] = r; p[1] = g; p[2] = b;
        };
        setPx(48, 6, 0, 255, 255); // snout tip (c=3 -> center cols 3,4)
        setPx(45, 4, 0, 200, 255); // front-left mouth edge (c=1 -> bridges cols 1..6)
        setPx(43, 3, 0, 180, 255); // lower lip edge (c=0 -> bridges full cols 0..7)
        setPx(47, 15, 255, 0, 0);  // nose tip on top U218 row 0

        uint16_t top[64], bottom[64];
        BuildBridgeFrames(hub75, false, 0, top, bottom);
        // gy=15 -> oy=0 -> top[0*8 + col]: c=2..3 -> cols 2,3,4,5 lit red
        assert(top[0 * 8 + 3] == ToRgb565(255, 0, 0) && top[0 * 8 + 4] == ToRgb565(255, 0, 0));
        assert(top[0 * 8 + 0] == 0);
        // gy=6 -> oy=9 -> bottom[1*8 + col]: cols 3,4 lit cyan, cols 0..2 dark
        assert(bottom[1 * 8 + 3] == ToRgb565(0, 255, 255) && bottom[1 * 8 + 4] == ToRgb565(0, 255, 255));
        assert(bottom[1 * 8 + 0] == 0);
        // gy=3 -> oy=12 -> bottom[4*8 + col]: full width cols 0..7 bridged symmetrically
        for (int col = 0; col < 8; ++col) assert(bottom[4 * 8 + col] == ToRgb565(0, 180, 255));

        // Hidden mouth (all mouth rows gy=0..12 black) -> both U218 matrices cleared.
        std::memset(hub75, 0, sizeof(hub75));
        setPx(47, 15, 255, 0, 0); // nose only, no mouth
        BuildBridgeFrames(hub75, false, 0, top, bottom);
        for (int i = 0; i < 64; ++i) assert(top[i] == 0 && bottom[i] == 0);

        // Media mode mirrors exact front 4 columns (x=60..63) without smearing.
        std::memset(hub75, 0, sizeof(hub75));
        setPx(60, 0, 255, 0, 0);   // c=0 -> cols 0 and 7 on bottom row 7
        setPx(63, 15, 0, 255, 0);  // c=3 -> cols 3 and 4 on top row 0
        BuildBridgeFrames(hub75, true, 0, top, bottom);
        assert(bottom[7 * 8 + 0] == 0xF800 && bottom[7 * 8 + 7] == 0xF800 && bottom[7 * 8 + 3] == 0);
        assert(top[0 * 8 + 3] == 0x07E0 && top[0 * 8 + 4] == 0x07E0 && top[0 * 8 + 0] == 0);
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
