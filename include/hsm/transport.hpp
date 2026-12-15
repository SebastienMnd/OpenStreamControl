#pragma once

#include "hsm/types.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace osc::hsm {

// Abstract hardware transport interface (Pure Native USB — zero proprietary SDK)
// Implemented by Stream200XlrWinUsb (Phase 1) and future Stream100Driver / libusb backends.
class IDeviceTransport {
public:
    virtual ~IDeviceTransport() = default;

    virtual bool open(std::string& outError) = 0;
    virtual void close() noexcept = 0;
    [[nodiscard]] virtual bool isOpen() const noexcept = 0;

    [[nodiscard]] virtual const DeviceHandshakeInfo& handshakeInfo() const noexcept = 0;

    // Poll physical buttons & rotary encoders (cmdId = 0x01)
    virtual bool pollRawInput(std::vector<uint8_t>& outPayload, std::string& outError) = 0;

    // Control up to 17 physical LEDs (bits 0..16, cmdId = 0x06, flags = 0x01)
    virtual bool setLeds(uint32_t mask, uint32_t solidOn, uint32_t blink, std::string& outError) = 0;

    // Set LCD backlight brightness (cmdId = 0x06, flags = 0x02)
    virtual bool setScreenBrightness(uint32_t level, std::string& outError) = 0;

    // Configure XLR microphone DSP chain (cmdId = 0x03)
    virtual bool setMicDsp(const Hsm02MicDspPacket& settings, std::string& outError) = 0;

    // Configure internal audio mixer & Creator/Audience switches (cmdId = 0x04)
    virtual bool setAudioMixer(const Hsm02AudioMixerPacket& settings, std::string& outError) = 0;

    // Push a full 480x272 RGB565 framebuffer (261,120 bytes) to the LCD (cmdId = 0x08, flags = 0x05)
    virtual bool writeFrameRgb565(std::span<const uint8_t> rgb565Frame, std::string& outError) = 0;
};

} // namespace osc::hsm
