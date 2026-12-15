#include "hsm/gesture_detector.hpp"
#include "hsm/input_state.hpp"
#include "hsm/mic_dsp.hpp"
#include "hsm/mixer.hpp"
#include "hsm/stream100.hpp"
#include "hsm/stream200_xlr.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

int gFailures = 0;

#define EXPECT_TRUE(cond)                                                              \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " #cond "\n";\
            ++gFailures;                                                               \
        }                                                                              \
    } while (0)

#define EXPECT_EQ(a, b)                                                                \
    do {                                                                               \
        if ((a) != (b)) {                                                              \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " #a " != " #b "\n";\
            ++gFailures;                                                               \
        }                                                                              \
    } while (0)

std::vector<uint8_t> makeBaseline92() {
    std::vector<uint8_t> raw(92, 0);
    // Set volume float at offset 68 = 2.0f (real captured MIN deadzone)
    float v = 2.0f;
    std::memcpy(raw.data() + 68, &v, sizeof(float));
    // Set 4 signed encoder counters at 72..79
    int16_t encs[4] = { 2820, 37, -77, 119 };
    std::memcpy(raw.data() + 72, encs, sizeof(encs));
    raw[85] = 1; // Creator mode
    raw[90] = 0; // Unmuted
    return raw;
}

void testDecodeHsm02Input() {
    auto raw = makeBaseline92();
    raw[0] = 0x04 | 0x10; // Creator/Audience + VolumeClick
    raw[1] = 0x05;        // Bottom1 + Bottom3
    raw[2] = 0x02;        // Encoder2 click
    raw[90] = 0x40;       // Volume muted

    auto stOpt = osc::hsm::decodeHsm02Input(raw);
    EXPECT_TRUE(stOpt.has_value());
    const auto& st = *stOpt;

    EXPECT_TRUE(st.btnCreatorAud);
    EXPECT_TRUE(st.btnVolumeClick);
    EXPECT_TRUE(!st.btnPanic);
    EXPECT_TRUE(st.bottomButtons[0] && !st.bottomButtons[1] && st.bottomButtons[2] && !st.bottomButtons[3]);
    EXPECT_TRUE(!st.encoderClicks[0] && st.encoderClicks[1]);
    EXPECT_EQ(st.encoderCounters[0], 2820);
    EXPECT_EQ(st.encoderCounters[2], -77);
    EXPECT_EQ(st.volumeNormalized, 0.0f); // 2.0f inside MIN deadzone
    EXPECT_TRUE(st.isCreatorMode);
    EXPECT_TRUE(st.isVolumeMuted);

    // Test MAX volume (10000.0f)
    float vmax = 10000.0f;
    std::memcpy(raw.data() + 68, &vmax, sizeof(float));
    auto stMax = osc::hsm::decodeHsm02Input(raw);
    EXPECT_TRUE(stMax.has_value());
    EXPECT_EQ(stMax->volumeNormalized, 1.0f);
}

void testLedVolumeRing() {
    using namespace osc::hsm;
    EXPECT_EQ(Hsm02Led::volumeRingForLevel(0.0f), 0u);
    EXPECT_EQ(Hsm02Led::volumeRingForLevel(0.125f), Hsm02Led::VolRing1);
    EXPECT_EQ(Hsm02Led::volumeRingForLevel(1.0f), Hsm02Led::VolRingMask);
}

void testBottomButtonMultigestures() {
    using namespace osc::hsm;
    using Clock = Hsm02InputProcessor::Clock;
    using ms = std::chrono::milliseconds;

    GestureConfig cfg{};
    cfg.longPressMs = 450;
    cfg.doubleClickMs = 250;
    Hsm02InputProcessor proc(cfg);

    auto t0 = Clock::now();
    Hsm02InputState st{};
    (void)proc.update(st, t0); // init

    // 1. Short press on Bottom1 (index 0)
    st.bottomButtons[0] = true;
    EXPECT_TRUE(proc.update(st, t0 + ms(20)).empty());
    st.bottomButtons[0] = false;
    EXPECT_TRUE(proc.update(st, t0 + ms(100)).empty());
    auto evShort = proc.update(st, t0 + ms(400)); // > doubleClickMs
    EXPECT_EQ(evShort.size(), 1u);
    EXPECT_EQ(evShort[0].type, InputEvent::Type::BottomButtonGesture);
    EXPECT_EQ(evShort[0].index, 0);
    EXPECT_EQ(evShort[0].gesture, BottomGesture::ShortPress);

    // 2. Double click on Bottom2 (index 1)
    auto t1 = t0 + ms(1000);
    st.bottomButtons[1] = true;  (void)proc.update(st, t1);
    st.bottomButtons[1] = false; (void)proc.update(st, t1 + ms(60));
    st.bottomButtons[1] = true;  (void)proc.update(st, t1 + ms(140));
    st.bottomButtons[1] = false;
    auto evDbl = proc.update(st, t1 + ms(200));
    EXPECT_EQ(evDbl.size(), 1u);
    EXPECT_EQ(evDbl[0].gesture, BottomGesture::DoubleClick);
    EXPECT_EQ(evDbl[0].index, 1);

    // 3. Long press on Bottom4 (index 3)
    auto t2 = t0 + ms(2000);
    st.bottomButtons[3] = true;
    (void)proc.update(st, t2);
    auto evLong = proc.update(st, t2 + ms(500));
    EXPECT_EQ(evLong.size(), 1u);
    EXPECT_EQ(evLong[0].gesture, BottomGesture::LongPress);
    EXPECT_EQ(evLong[0].index, 3);
    st.bottomButtons[3] = false;
    EXPECT_TRUE(proc.update(st, t2 + ms(600)).empty()); // release after long press must not fire short press
}

void testMixerDbCurve() {
    using osc::hsm::Stream200XlrWinUsb;
    EXPECT_EQ(Stream200XlrWinUsb::percentToMixerDb(0.0f), -120.0f);
    EXPECT_EQ(Stream200XlrWinUsb::percentToMixerDb(0.10f), -120.0f);
    EXPECT_TRUE(std::fabs(Stream200XlrWinUsb::percentToMixerDb(100.0f) - 0.0f) < 0.001f);
    EXPECT_TRUE(std::fabs(Stream200XlrWinUsb::percentToMixerDb(50.0f) - (-12.125f)) < 0.001f);
}

void testStream100FramingAndCapabilities() {
    using namespace osc::hsm;

    const auto cap100 = DeviceCapabilities::stream100();
    const auto cap200 = DeviceCapabilities::stream200Xlr();
    EXPECT_TRUE(!cap100.hasIntegratedSoundCard && !cap100.hasXlrMicDsp);
    EXPECT_TRUE(cap200.hasIntegratedSoundCard && cap200.hasXlrMicDsp && cap200.hasFullRgb565Framebuffer);

    // TX 'S''M' frame + CRC-16 + 64-byte padding
    const std::vector<uint8_t> tlv = { 0x11, 0x00 };
    const auto tx = hsm01::buildTxFrame(tlv, 64);
    EXPECT_EQ(tx.size(), 64u);
    EXPECT_EQ(tx[0], 0x53u); // 'S'
    EXPECT_EQ(tx[1], 0x4Du); // 'M'
    EXPECT_EQ(tx[2], 8u);    // logical length = 6 + 2
    EXPECT_EQ(tx[3], 0u);
    const uint16_t expectedCrc = hsm01::computeTxCrc16(std::span<const uint8_t>(tx.data(), 8));
    const uint16_t storedCrc   = static_cast<uint16_t>(tx[4] | (tx[5] << 8));
    EXPECT_EQ(storedCrc, expectedCrc);

    // RX 's''m' frame + 8-bit additive checksum (sum % 256 == 0)
    std::vector<uint8_t> rx = { 0x73, 0x6D, 9, 0x00, 0x01, 0x00, 0x02, 0xAA, 0x55 };
    uint8_t sum = 0;
    for (uint8_t b : rx) sum = static_cast<uint8_t>(sum + b);
    rx[3] = static_cast<uint8_t>(0u - sum);
    EXPECT_TRUE(hsm01::validateRxFrame(rx));

    hsm01::RxParsedPacket parsed{};
    EXPECT_TRUE(hsm01::parseRxFrame(rx, parsed));
    EXPECT_EQ(parsed.packetId, 1u);
    EXPECT_EQ(parsed.packetType, 2u);
    EXPECT_EQ(parsed.payload.size(), 2u);
    EXPECT_EQ(parsed.payload[0], 0xAAu);

    // Corrupt 1 byte -> must fail checksum
    rx[7] ^= 0x01u;
    EXPECT_TRUE(!hsm01::validateRxFrame(rx));
}

} // namespace

int main() {
    testDecodeHsm02Input();
    testLedVolumeRing();
    testBottomButtonMultigestures();
    testMixerDbCurve();
    testStream100FramingAndCapabilities();

    if (gFailures == 0) {
        std::cout << "[PASS] Tous les tests unitaires libhsm_usb (Stream 200 XLR + Stream 100) ont reussi !\n";
        return 0;
    }
    std::cerr << "[FAIL] " << gFailures << " echec(s).\n";
    return 1;
}
