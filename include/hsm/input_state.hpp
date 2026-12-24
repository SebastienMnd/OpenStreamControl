#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace osc::hsm {

// ---------------------------------------------------------------------------
// Stream 200 XLR — Verified 17 Physical LEDs (cmdId = 0x06, flags = 0x01)
// Mapped live on VID_06F8&PID_E054 (FW 2.39)
// ---------------------------------------------------------------------------
namespace Hsm02Led {
    inline constexpr uint32_t Bottom1     = 1u << 0;  // 0x00001
    inline constexpr uint32_t Bottom2     = 1u << 1;  // 0x00002
    inline constexpr uint32_t Bottom3     = 1u << 2;  // 0x00004
    inline constexpr uint32_t Bottom4     = 1u << 3;  // 0x00008

    inline constexpr uint32_t VolRing1    = 1u << 4;  // 0x00010
    inline constexpr uint32_t VolRing2    = 1u << 5;  // 0x00020
    inline constexpr uint32_t VolRing3    = 1u << 6;  // 0x00040
    inline constexpr uint32_t VolRing4    = 1u << 7;  // 0x00080
    inline constexpr uint32_t VolRing5    = 1u << 8;  // 0x00100
    inline constexpr uint32_t VolRing6    = 1u << 9;  // 0x00200
    inline constexpr uint32_t VolRing7    = 1u << 10; // 0x00400
    inline constexpr uint32_t VolRing8    = 1u << 11; // 0x00800
    inline constexpr uint32_t VolRingMask = 0x00FF0u; // bits 4..11

    inline constexpr uint32_t Audience    = 1u << 12; // 0x01000
    inline constexpr uint32_t Creator     = 1u << 13; // 0x02000
    inline constexpr uint32_t Link        = 1u << 14; // 0x04000
    inline constexpr uint32_t Page        = 1u << 15; // 0x08000
    inline constexpr uint32_t Panic       = 1u << 16; // 0x10000

    inline constexpr uint32_t AllMask     = 0x1FFFFu; // 17 LEDs (bits 0..16)

    // Compute bitmask lighting 0..8 LEDs around the output volume potentiometer
    [[nodiscard]] constexpr uint32_t volumeRingForLevel(float level01) noexcept {
        if (level01 <= 0.005f) return 0u;
        int lit = static_cast<int>(level01 * 8.0f + 0.5f);
        if (lit < 1) lit = 1;
        if (lit > 8) lit = 8;
        uint32_t mask = 0u;
        for (int i = 0; i < lit; ++i) {
            mask |= (1u << (4 + i));
        }
        return mask;
    }
} // namespace Hsm02Led

// ---------------------------------------------------------------------------
// Stream 200 XLR — Decoded 92-Byte Input Report (cmdId = 0x01)
// ---------------------------------------------------------------------------
struct Hsm02InputState {
    // Instantaneous pressed states — Side / System buttons (offset 0)
    bool btnPanic          = false; // offset 0, bit 0 (0x01)
    bool btnPage           = false; // offset 0, bit 1 (0x02)
    bool btnCreatorAud     = false; // offset 0, bit 2 (0x04)
    bool btnLink           = false; // offset 0, bit 3 (0x08)
    bool btnVolumeClick    = false; // offset 0, bit 4 (0x10)

    // Instantaneous pressed states — 4 Bottom Action Buttons (offset 1, bits 0..3)
    // Only these 4 buttons support multigestures (Short / Long / Double-click)
    std::array<bool, 4> bottomButtons{};

    // Instantaneous pressed states — 4 Main Encoder Clicks (offset 2, bits 0..3)
    std::array<bool, 4> encoderClicks{};

    // 4 Main Endless Rotary Encoders raw signed counters (offsets 72..79, int16 LE)
    // Increasing = Clockwise (CW), Decreasing = Counter-Clockwise (CCW)
    std::array<int16_t, 4> encoderCounters{};

    // Analog Output Volume Potentiometer (offset 68..71, float 0..10000 -> normalized 0.0..1.0)
    float volumeRaw        = 0.0f;
    float volumeNormalized = 0.0f;

    // Firmware latched states
    bool isCreatorMode     = true;  // offset 85, bit 0 (0x01): 1 = Creator, 0 = Audience (other bits e.g. 0x02 may be set)
    bool isVolumeMuted     = false; // offset 90, bit 6 (0x40)
};

// Decode raw payload returned by Stream200XlrWinUsb::pollRawInput() (expects >= 92 bytes)
[[nodiscard]] std::optional<Hsm02InputState> decodeHsm02Input(std::span<const uint8_t> rawPayload) noexcept;

} // namespace osc::hsm
