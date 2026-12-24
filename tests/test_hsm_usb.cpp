#include "hsm/gesture_detector.hpp"
#include "hsm/input_state.hpp"
#include "hsm/mic_dsp.hpp"
#include "hsm/mixer.hpp"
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

    // Test MAX volume (10000.0f) + Creator/Audience bit 0 with bit 1 set (0x02 = Audience, 0x03 = Creator)
    float vmax = 10000.0f;
    std::memcpy(raw.data() + 68, &vmax, sizeof(float));
    raw[85] = 0x02; // Audience with bit 1 set
    auto stAud = osc::hsm::decodeHsm02Input(raw);
    EXPECT_TRUE(stAud.has_value());
    EXPECT_EQ(stAud->volumeNormalized, 1.0f);
    EXPECT_TRUE(!stAud->isCreatorMode);

    raw[85] = 0x03; // Creator with bit 1 set
    auto stCre = osc::hsm::decodeHsm02Input(raw);
    EXPECT_TRUE(stCre.has_value());
    EXPECT_TRUE(stCre->isCreatorMode);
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

} // namespace

int main() {
    testDecodeHsm02Input();
    testLedVolumeRing();
    testBottomButtonMultigestures();
    testMixerDbCurve();

    if (gFailures == 0) {
        std::cout << "[PASS] Tous les tests unitaires libhsm_usb (Stream 200 XLR) ont reussi !\n";
        return 0;
    }
    std::cerr << "[FAIL] " << gFailures << " echec(s).\n";
    return 1;
}
