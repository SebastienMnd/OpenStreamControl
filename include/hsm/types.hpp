#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace osc::hsm {

// ---------------------------------------------------------------------------
// USB Identifiers & Interface GUIDs (verified on live Stream 200 XLR & binaries)
// ---------------------------------------------------------------------------
inline constexpr uint16_t kVendorIdHercules      = 0x06F8;
inline constexpr uint16_t kProductIdStream100    = 0xE053;
inline constexpr uint16_t kProductIdStream200Xlr = 0xE054;
inline constexpr uint16_t kProductIdStream200Dfu = 0xE055;

// Stream 200 XLR (HSM02) WinUSB Control interface (IF 3, Alt 1)
// GUID: {2F8F6C67-09AD-4F77-AF58-3612A4697378}
inline constexpr uint8_t  kHsm02InterfaceNumber  = 3;
inline constexpr uint8_t  kHsm02AltSettingActive = 1;
inline constexpr uint8_t  kHsm02EpOutBulk        = 0x01;
inline constexpr uint8_t  kHsm02EpInBulk         = 0x81;

// Stream 200 XLR LCD geometry (480x272 RGB565 = 261,120 bytes)
inline constexpr uint16_t kLcdWidth              = 480;
inline constexpr uint16_t kLcdHeight             = 272;
inline constexpr uint32_t kLcdFrameBytesRgb565   = kLcdWidth * kLcdHeight * 2u; // 0x3FC00
inline constexpr uint32_t kMaxLedsCount          = 17;                         // bits 0..16

// ---------------------------------------------------------------------------
// HSM02 Wire Protocol Structures (Little-Endian, packed)
// ---------------------------------------------------------------------------
enum class Hsm02Cmd : uint8_t {
    GetDeviceInput       = 0x01,
    SetDeviceMicSettings = 0x03,
    SetDeviceAudioMixer  = 0x04,
    SetVuMeter           = 0x05,
    SetLedAndBrightness  = 0x06,
    SetLabelOrIcon       = 0x07,
    ScreenControl        = 0x08,
    SetFactoryCode       = 0x09,
    GetFactoryCode       = 0x0A,
};

#pragma pack(push, 1)

struct Hsm02PacketHeader {
    uint32_t totalSize = 12;   // +0x00: Total packet length (header + payload)
    uint8_t  direction = 0x01; // +0x04: 0x01 = Host -> Device
    uint8_t  cmdId     = 0x00; // +0x05: Hsm02Cmd
    uint8_t  uniqueId  = 0x01; // +0x06: Rolling counter 0x01..0xFF (never 0)
    uint8_t  reserved  = 0x00; // +0x07: 0x00
    uint32_t status    = 0x00; // +0x08: 0 in TX, status code in RX
};
static_assert(sizeof(Hsm02PacketHeader) == 12, "Hsm02PacketHeader must be 12 bytes");

struct Hsm02LedBrightnessPacket {
    Hsm02PacketHeader header;
    uint32_t flags           = 0; // +0x0C: 0x01 = LEDs, 0x02 = Brightness
    uint32_t ledsMask        = 0; // +0x10: Bitmask of LEDs to update (bits 0..16)
    uint32_t ledsStatus      = 0; // +0x14: Solid ON bits (masked with ~ledsBlinkStatus)
    uint32_t ledsBlinkStatus = 0; // +0x18: Blinking bits
    uint32_t screenBrightness = 0; // +0x1C: Screen brightness level
};
static_assert(sizeof(Hsm02LedBrightnessPacket) == 0x20, "Hsm02LedBrightnessPacket must be 32 bytes");

struct Hsm02MicDspPacket {
    Hsm02PacketHeader header;
    uint32_t flags                 = 0x7FFF; // +0x0C: 0x7FFF all + EQ band 0; 0x0400 EQ bands 1..5
    int32_t  micGainDb             = 10;     // +0x10
    float    noiseGateThresholdDb  = -100.f; // +0x14
    float    noiseGateAttackMs     = 1.f;    // +0x18
    float    noiseGateReleaseMs    = 10.f;   // +0x1C
    float    compThresholdDb       = 0.f;    // +0x20
    float    compRatio             = 1.f;    // +0x24
    uint16_t compIndex             = 1;      // +0x28
    uint16_t compReserved          = 0;      // +0x2A
    float    compAttackMs          = 2.f;    // +0x2C
    float    compReleaseMs         = 12.f;   // +0x30
    float    compBiasGainDb        = 4.f;    // +0x34
    uint16_t eqBandIndex           = 0;      // +0x38 (0..5)
    uint16_t eqFilterType          = 0;      // +0x3A (1=LowCut..5=HighShelf)
    float    eqFrequencyHz         = 1000.f; // +0x3C
    float    eqQ                   = 1.4142f;// +0x40
    float    eqGainDb              = 0.f;    // +0x44
    uint32_t phantomPower48V       = 0;      // +0x48 (0=OFF, 1=ON)
    float    limiterThresholdDb    = -6.f;   // +0x4C
    float    limiterAttackMs       = 1.f;    // +0x50
    float    limiterReleaseMs      = 60.f;   // +0x54
};
static_assert(sizeof(Hsm02MicDspPacket) == 0x58, "Hsm02MicDspPacket must be 88 bytes");

struct Hsm02AudioMixerPacket {
    Hsm02PacketHeader header;
    uint32_t flags        = 0;   // +0x0C: 0x01=switches, 0x02=volume, etc.
    uint32_t switchMask   = 0;   // +0x10
    uint32_t switchState  = 0;   // +0x14
    uint32_t volumeMask   = 0;   // +0x18
    float    volumeInDb   = 0.f; // +0x1C
    uint32_t muteMask     = 0;   // +0x20
    uint32_t muteStatus   = 0;   // +0x24
};
static_assert(sizeof(Hsm02AudioMixerPacket) == 0x28, "Hsm02AudioMixerPacket must be 40 bytes");

struct Hsm02ScreenHeader {
    Hsm02PacketHeader header;
    uint32_t flags          = 0; // +0x0C: 0x01/0x03 refresh, 0x05 WriteNewFrame, 0x10 PageMode
    uint32_t reserved0      = 0; // +0x10
    uint32_t byteOffset     = 0; // +0x14
    uint32_t remainingBytes = 0; // +0x18
    uint32_t chunkLen       = 0; // +0x1C
    uint32_t reserved1      = 0; // +0x20
    uint32_t pageAndMode    = 0; // +0x24
};
static_assert(sizeof(Hsm02ScreenHeader) == 0x28, "Hsm02ScreenHeader must be 40 bytes");

#pragma pack(pop)

// ---------------------------------------------------------------------------
// High-Level Info & Helpers
// ---------------------------------------------------------------------------
struct DeviceHandshakeInfo {
    uint8_t  protocolVersionMajor = 0;
    uint8_t  protocolVersionMinor = 0;
    uint32_t maxTxBufferSize      = 0;
    uint32_t maxRxBufferSize      = 0;
    std::string devicePath;
};

[[nodiscard]] constexpr uint16_t packRgb565(uint8_t r, uint8_t g, uint8_t b) noexcept {
    return static_cast<uint16_t>(
        ((static_cast<uint16_t>(r) & 0xF8u) << 8) |
        ((static_cast<uint16_t>(g) & 0xFCu) << 3) |
        ((static_cast<uint16_t>(b) & 0xF8u) >> 3)
    );
}

} // namespace osc::hsm
