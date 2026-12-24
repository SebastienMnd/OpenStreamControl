#include "hsm/gesture_detector.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace osc::hsm {

namespace {

inline constexpr size_t kMinHsm02InputBytes = 92;
inline constexpr float  kVolumeMaxRaw       = 10000.0f;
inline constexpr float  kVolumeDeadzoneLow  = 15.0f;
inline constexpr float  kVolumeDeadzoneHigh = 9985.0f;

template <typename T>
T readLe(std::span<const uint8_t> buf, size_t offset) noexcept {
    T val{};
    std::memcpy(&val, buf.data() + offset, sizeof(T));
    return val;
}

} // namespace

std::optional<Hsm02InputState> decodeHsm02Input(std::span<const uint8_t> raw) noexcept {
    if (raw.size() < kMinHsm02InputBytes) {
        return std::nullopt;
    }

    Hsm02InputState st{};

    // Offset 0: Side / System buttons
    const uint8_t b0  = raw[0];
    st.btnPanic       = (b0 & 0x01u) != 0;
    st.btnPage        = (b0 & 0x02u) != 0;
    st.btnCreatorAud  = (b0 & 0x04u) != 0;
    st.btnLink        = (b0 & 0x08u) != 0;
    st.btnVolumeClick = (b0 & 0x10u) != 0;

    // Offset 1: 4 Bottom Action Buttons
    const uint8_t b1 = raw[1];
    for (size_t i = 0; i < 4; ++i) {
        st.bottomButtons[i] = (b1 & (1u << i)) != 0;
    }

    // Offset 2: 4 Main Encoder Clicks
    const uint8_t b2 = raw[2];
    for (size_t i = 0; i < 4; ++i) {
        st.encoderClicks[i] = (b2 & (1u << i)) != 0;
    }

    // Offset 68..71: Analog Volume Potentiometer (IEEE-754 float 0..10000)
    const float rawVol = readLe<float>(raw, 68);
    st.volumeRaw = rawVol;
    if (rawVol <= kVolumeDeadzoneLow) {
        st.volumeNormalized = 0.0f;
    } else if (rawVol >= kVolumeDeadzoneHigh) {
        st.volumeNormalized = 1.0f;
    } else {
        st.volumeNormalized = std::clamp(rawVol / kVolumeMaxRaw, 0.0f, 1.0f);
    }

    // Offset 72..79: 4 Signed 16-bit Encoder Counters (E1..E4)
    for (size_t i = 0; i < 4; ++i) {
        st.encoderCounters[i] = readLe<int16_t>(raw, 72 + i * 2);
    }

    // Firmware latched states (offset 85 bit 0: 1=Creator, 0=Audience; higher bits like 0x02 may be set!)
    st.isCreatorMode = (raw[85] & 0x01u) != 0;
    st.isVolumeMuted = (raw[90] & 0x40u) != 0;

    return st;
}

std::vector<InputEvent> Hsm02InputProcessor::update(const Hsm02InputState& state, Clock::time_point now) {
    std::vector<InputEvent> events;

    if (!initialized_) {
        initialized_ = true;
        prev_ = state;
        lastReportedVolume_ = state.volumeNormalized;
        for (auto& t : lastEncoderClickTime_) {
            t = now - std::chrono::seconds(10);
        }
        for (auto& t : lastEncoderHeldTime_) {
            t = now - std::chrono::seconds(10);
        }
        for (auto& t : lastEncoderMoveTime_) {
            t = now - std::chrono::seconds(10);
        }
        encoderDeadzoneAccum_.fill(0);
        encoderActive_.fill(false);
        return events;
    }

    // 1. System / side buttons (rising edge)
    auto checkSys = [&](bool nowPressed, bool wasPressed, SystemButton sb) {
        if (nowPressed && !wasPressed) {
            InputEvent ev{};
            ev.type = InputEvent::Type::SystemButtonPressed;
            ev.systemButton = sb;
            events.push_back(ev);
        }
    };
    checkSys(state.btnPanic,       prev_.btnPanic,       SystemButton::Panic);
    checkSys(state.btnPage,        prev_.btnPage,        SystemButton::Page);
    checkSys(state.btnCreatorAud,  prev_.btnCreatorAud,  SystemButton::CreatorAudience);
    checkSys(state.btnLink,        prev_.btnLink,        SystemButton::Link);
    checkSys(state.btnVolumeClick, prev_.btnVolumeClick, SystemButton::VolumeClick);

    // 2. Creator/Audience or Volume Mute latched state change
    if (state.isCreatorMode != prev_.isCreatorMode || state.isVolumeMuted != prev_.isVolumeMuted) {
        InputEvent ev{};
        ev.type = InputEvent::Type::ModeOrMuteChanged;
        ev.isCreatorMode = state.isCreatorMode;
        ev.isVolumeMuted = state.isVolumeMuted;
        events.push_back(ev);
    }

    // 3. 4 Main Encoders (Debounced Simple Click + Rotation with 4-tick deadzone & click-jitter suppression)
    for (uint8_t i = 0; i < 4; ++i) {
        const auto sinceClickMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - lastEncoderClickTime_[i]
        ).count();

        if (state.encoderClicks[i]) {
            // Continuously refresh hold timestamp so suppression window starts AFTER release
            lastEncoderHeldTime_[i] = now;
            encoderDeadzoneAccum_[i] = 0;
            encoderActive_[i] = false;
        }

        if (state.encoderClicks[i] && !prev_.encoderClicks[i]) {
            if (sinceClickMs >= cfg_.encoderClickDebounceMs) {
                lastEncoderClickTime_[i] = now;
                InputEvent ev{};
                ev.type = InputEvent::Type::EncoderClicked;
                ev.index = i;
                events.push_back(ev);
            }
        }

        const int32_t delta = static_cast<int32_t>(
            static_cast<int16_t>(state.encoderCounters[i] - prev_.encoderCounters[i])
        );
        if (delta != 0) {
            const auto sinceReleaseMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - lastEncoderHeldTime_[i]
            ).count();
            const bool suppressClick = state.encoderClicks[i] ||
                                       (sinceReleaseMs < cfg_.clickSuppressMs);
            if (suppressClick) {
                encoderDeadzoneAccum_[i] = 0;
                encoderActive_[i] = false;
            } else {
                const auto sinceMoveMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - lastEncoderMoveTime_[i]
                ).count();
                if (sinceMoveMs > cfg_.encoderIdleResetMs) {
                    encoderDeadzoneAccum_[i] = 0;
                    encoderActive_[i] = false;
                }
                lastEncoderMoveTime_[i] = now;

                int32_t emitDelta = 0;
                if (encoderActive_[i] || cfg_.encoderDeadzoneTicks <= 0) {
                    emitDelta = delta;
                } else {
                    encoderDeadzoneAccum_[i] += delta;
                    if (std::abs(encoderDeadzoneAccum_[i]) > cfg_.encoderDeadzoneTicks) {
                        encoderActive_[i] = true;
                        emitDelta = (encoderDeadzoneAccum_[i] > 0)
                            ? (encoderDeadzoneAccum_[i] - cfg_.encoderDeadzoneTicks)
                            : (encoderDeadzoneAccum_[i] + cfg_.encoderDeadzoneTicks);
                        encoderDeadzoneAccum_[i] = 0;
                    }
                }

                if (emitDelta != 0) {
                    InputEvent ev{};
                    ev.type = InputEvent::Type::EncoderRotated;
                    ev.index = i;
                    ev.encoderDelta = emitDelta;
                    events.push_back(ev);
                }
            }
        }
    }

    // 4. Analog Output Volume Potentiometer
    if (std::fabs(state.volumeNormalized - lastReportedVolume_) >= cfg_.volumeEpsilon) {
        lastReportedVolume_ = state.volumeNormalized;
        InputEvent ev{};
        ev.type = InputEvent::Type::VolumeChanged;
        ev.volumeNormalized = state.volumeNormalized;
        events.push_back(ev);
    }

    // 5. 4 Bottom Action Buttons — Multigestures ONLY here (Short / Long / Double-Click)
    for (uint8_t i = 0; i < 4; ++i) {
        auto& tr = bottomTrackers_[i];
        const bool pressed = state.bottomButtons[i];

        if (pressed && !tr.wasPressed) {
            // Rising edge
            tr.pressTime = now;
            tr.longFired = false;
        } else if (pressed && tr.wasPressed) {
            // Held down: check LongPress threshold
            if (!tr.longFired) {
                const auto heldMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - tr.pressTime
                ).count();
                if (heldMs >= cfg_.longPressMs) {
                    tr.longFired = true;
                    tr.waitingSecond = false;
                    InputEvent ev{};
                    ev.type = InputEvent::Type::BottomButtonGesture;
                    ev.index = i;
                    ev.gesture = BottomGesture::LongPress;
                    events.push_back(ev);
                }
            }
        } else if (!pressed && tr.wasPressed) {
            // Falling edge
            if (!tr.longFired) {
                if (tr.waitingSecond) {
                    const auto gapMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        now - tr.firstReleaseTime
                    ).count();
                    if (gapMs <= cfg_.doubleClickMs) {
                        tr.waitingSecond = false;
                        InputEvent ev{};
                        ev.type = InputEvent::Type::BottomButtonGesture;
                        ev.index = i;
                        ev.gesture = BottomGesture::DoubleClick;
                        events.push_back(ev);
                    } else {
                        tr.firstReleaseTime = now;
                    }
                } else {
                    tr.waitingSecond = true;
                    tr.firstReleaseTime = now;
                }
            }
        } else if (!pressed && tr.waitingSecond) {
            // Timeout waiting for second click -> emit ShortPress
            const auto waitMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - tr.firstReleaseTime
            ).count();
            if (waitMs > cfg_.doubleClickMs) {
                tr.waitingSecond = false;
                InputEvent ev{};
                ev.type = InputEvent::Type::BottomButtonGesture;
                ev.index = i;
                ev.gesture = BottomGesture::ShortPress;
                events.push_back(ev);
            }
        }

        tr.wasPressed = pressed;
    }

    prev_ = state;
    return events;
}

} // namespace osc::hsm
