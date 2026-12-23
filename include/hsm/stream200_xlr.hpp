#pragma once

#include "hsm/transport.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace osc::hsm {

// Pure Native WinUSB transport for Hercules Stream 200 XLR (VID 06F8 / PID E054)
// Talks directly to IF 3 Alt 1 (EP 0x01 OUT / EP 0x81 IN) via Windows winusb.dll.
class Stream200XlrWinUsb final : public IDeviceTransport {
public:
    Stream200XlrWinUsb() = default;
    ~Stream200XlrWinUsb() override;

    Stream200XlrWinUsb(const Stream200XlrWinUsb&) = delete;
    Stream200XlrWinUsb& operator=(const Stream200XlrWinUsb&) = delete;

    bool open(std::string& outError) override;
    void close() noexcept override;
    [[nodiscard]] bool isOpen() const noexcept override;

    [[nodiscard]] const DeviceHandshakeInfo& handshakeInfo() const noexcept override {
        return info_;
    }

    bool pollRawInput(std::vector<uint8_t>& outPayload, std::string& outError) override;
    bool setLeds(uint32_t mask, uint32_t solidOn, uint32_t blink, std::string& outError) override;
    bool setScreenBrightness(uint32_t level, std::string& outError) override;
    bool setMicDsp(const Hsm02MicDspPacket& settings, std::string& outError) override;
    bool setAudioMixer(const Hsm02AudioMixerPacket& settings, std::string& outError) override;
    bool setMixerChannelVolume(uint8_t channelIndex, float percent0to100, std::string& outError);
    bool setMixerChannelMute(uint8_t channelIndex, bool muted, std::string& outError);
    bool setMixerSwitches(uint32_t switchMask, uint32_t switchState, std::string& outError);
    bool writeFrameRgb565(std::span<const uint8_t> rgb565Frame, std::string& outError) override;
    bool enableScreenRefresh(bool enable, std::string& outError);
    bool setPageAndMode(uint8_t page1Based, uint8_t mode1Based, std::string& outError);

    // Exact Hercules dB taper extracted from hsm_api_core_x64.dll:
    // < 0.15% -> -120.0 dB, else 12.125 * log2(percent / 100.0)
    [[nodiscard]] static float percentToMixerDb(float percent0to100) noexcept;

    // Low-level synchronous Bulk OUT (0x01) -> Bulk IN (0x81) RPC exchange
    bool transact(std::span<const uint8_t> txPacket,
                  std::vector<uint8_t>& rxPacket,
                  std::string& outError);

private:
    uint8_t nextUniqueId() noexcept;
    bool performEp0Handshake(std::string& outError);
    bool controlInVendor(uint8_t bRequest, uint16_t wValue, std::span<uint8_t> outBuf, std::string& outError);

    void* deviceHandle_ = nullptr; // HANDLE (INVALID_HANDLE_VALUE when closed)
    void* winUsbHandle_ = nullptr; // WINUSB_INTERFACE_HANDLE

    DeviceHandshakeInfo info_{};
    std::atomic<uint8_t> seqCounter_{0};
    mutable std::mutex ioMutex_;
    std::vector<uint8_t> txScratch_;
    std::vector<uint8_t> rxScratch_;
};

} // namespace osc::hsm
