#pragma once

#include "hsm/input_state.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

namespace osc::hsm {

// Multigestures are supported EXCLUSIVELY on the 4 bottom action buttons (0..3)
enum class BottomGesture : uint8_t {
    ShortPress,
    LongPress,
    DoubleClick,
};

enum class SystemButton : uint8_t {
    Panic,
    Page,
    CreatorAudience,
    Link,
    VolumeClick,
};

struct InputEvent {
    enum class Type : uint8_t {
        BottomButtonGesture, // 4 bottom buttons: Short / Long / Double-click
        EncoderRotated,      // 4 encoders: delta (CW > 0, CCW < 0)
        EncoderClicked,      // 4 encoders: simple click only
        SystemButtonPressed, // Panic, Page, Creator/Audience, Link, VolumeClick
        VolumeChanged,       // Analog potentiometer (0.0..1.0)
        ModeOrMuteChanged,   // Creator/Audience or Volume Mute state changed
    };

    Type type{};
    uint8_t index = 0;                 // 0..3 for bottom buttons & encoders
    BottomGesture gesture{};           // valid when BottomButtonGesture
    SystemButton systemButton{};       // valid when SystemButtonPressed
    int32_t encoderDelta = 0;          // valid when EncoderRotated
    float volumeNormalized = 0.0f;     // valid when VolumeChanged
    bool isCreatorMode = true;         // valid when ModeOrMuteChanged
    bool isVolumeMuted = false;        // valid when ModeOrMuteChanged
};

struct GestureConfig {
    int longPressMs            = 450;  // Hold duration to trigger LongPress on bottom buttons
    int doubleClickMs          = 280;  // Max gap between 2 releases for DoubleClick
    int clickSuppressMs        = 260;  // Ignore rotation ticks right during/after an encoder click
    int encoderClickDebounceMs = 250;  // Minimum gap between two encoder clicks (prevents switch bounce)
    int encoderDeadzoneTicks   = 2;    // Ignore first N raw ticks when starting rotation (deadzone)
    int encoderIdleResetMs     = 400;  // Re-arm deadzone after encoder stays idle for this duration
    float volumeEpsilon        = 0.006f; // Minimum analog change to emit VolumeChanged
};

class Hsm02InputProcessor {
public:
    using Clock = std::chrono::steady_clock;

    explicit Hsm02InputProcessor(GestureConfig cfg = {}) noexcept : cfg_(cfg) {}

    // Feed each polled Hsm02InputState and collect decoded high-level events
    std::vector<InputEvent> update(const Hsm02InputState& state, Clock::time_point now = Clock::now());

private:
    struct BottomBtnTracker {
        bool wasPressed      = false;
        bool longFired       = false;
        bool waitingSecond   = false;
        Clock::time_point pressTime{};
        Clock::time_point firstReleaseTime{};
    };

    GestureConfig cfg_{};
    bool initialized_ = false;
    Hsm02InputState prev_{};
    float lastReportedVolume_ = -1.0f;
    std::array<BottomBtnTracker, 4> bottomTrackers_{};
    std::array<Clock::time_point, 4> lastEncoderClickTime_{};
    std::array<Clock::time_point, 4> lastEncoderHeldTime_{};
    std::array<Clock::time_point, 4> lastEncoderMoveTime_{};
    std::array<int32_t, 4> encoderDeadzoneAccum_{};
    std::array<bool, 4> encoderActive_{};
};

} // namespace osc::hsm
