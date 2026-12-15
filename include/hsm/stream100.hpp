#pragma once

#include "hsm/types.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace osc::hsm {

// ---------------------------------------------------------------------------
// Hardware capability descriptor (unifies Stream 100 & Stream 200 XLR)
// ---------------------------------------------------------------------------
struct DeviceCapabilities {
    std::string modelName;
    uint16_t    vendorId  = kVendorIdHercules;
    uint16_t    productId = 0;

    bool hasIntegratedSoundCard   = false; // True on Stream 200 XLR, False on Stream 100
    bool hasXlrMicDsp             = false; // True on Stream 200 XLR, False on Stream 100
    bool hasFullRgb565Framebuffer = false; // True on Stream 200 XLR (480x272), False on Stream 100 (TLV 0x37)
    uint8_t encoderCount          = 4;
    uint8_t bottomButtonCount     = 4;
    uint8_t ledCount              = 0;

    [[nodiscard]] static DeviceCapabilities stream200Xlr() {
        return DeviceCapabilities{
            "Hercules Stream 200 XLR", kVendorIdHercules, kProductIdStream200Xlr,
            true, true, true, 4, 4, 17
        };
    }

    [[nodiscard]] static DeviceCapabilities stream100() {
        return DeviceCapabilities{
            "Hercules Stream 100", kVendorIdHercules, kProductIdStream100,
            false, false, false, 4, 4, 4
        };
    }
};

// ---------------------------------------------------------------------------
// Hercules Stream 100 (HSM01, VID 06F8 / PID E053) Wire Framing Helpers
// Reverse-engineered from hsm_api_core_x64.dll & HercStreamMixDevice.sys
// ---------------------------------------------------------------------------
namespace hsm01 {

// GUID: {ABEE8C27-397B-409D-B6DC-6161CA409D8D}
inline constexpr uint32_t kIoctlReadBulkIn     = 0x001E2000u; // METHOD_BUFFERED (64 B overlapped)
inline constexpr uint32_t kIoctlWriteBulkOut   = 0x001E2005u; // METHOD_IN_DIRECT
inline constexpr uint32_t kIoctlGetMaxOutPkt   = 0x001E2008u;
inline constexpr uint32_t kIoctlGetMaxInPkt    = 0x001E200Cu;
inline constexpr uint32_t kIoctlGetDeviceInfo  = 0x001E2010u;
inline constexpr uint32_t kIoctlResetPipesA    = 0x001E2024u;
inline constexpr uint32_t kIoctlResetPipesB    = 0x001E2034u;

inline constexpr size_t   kUsbFsPacketSize     = 64;

// CRC-16 (poly 0x8005, LSB-first reflected, init 0x0000) over header[0..3] + payload[6..len-1]
[[nodiscard]] uint16_t computeTxCrc16(std::span<const uint8_t> frameWithoutCrcApplied) noexcept;

// Build a complete padded TX 'S''M' frame from one or more TLV sub-commands (0x10..0x38)
[[nodiscard]] std::vector<uint8_t> buildTxFrame(std::span<const uint8_t> tlvPayload,
                                                size_t padMultiple = kUsbFsPacketSize);

// Verify an RX 's''m' frame: magic == "sm", len >= 7, sum(bytes[0..len-1]) % 256 == 0
[[nodiscard]] bool validateRxFrame(std::span<const uint8_t> rxFrame) noexcept;

struct RxParsedPacket {
    uint8_t packetId   = 0;
    uint8_t flags      = 0;
    uint8_t packetType = 0; // 0x01 = Inputs (43 B), 0x02 = DeviceStatus (incl. 9-byte S/N)
    std::vector<uint8_t> payload;
};

[[nodiscard]] bool parseRxFrame(std::span<const uint8_t> rxFrame, RxParsedPacket& out) noexcept;

} // namespace hsm01

// Pure Native Windows driver for Hercules Stream 100 (HSM01) via HercStreamMixDevice.sys IOCTLs
// Note: Sound card / XLR DSP methods are not applicable on Stream 100 (no integrated audio interface).
class Stream100WinDriver {
public:
    Stream100WinDriver() = default;
    ~Stream100WinDriver();

    Stream100WinDriver(const Stream100WinDriver&) = delete;
    Stream100WinDriver& operator=(const Stream100WinDriver&) = delete;

    [[nodiscard]] static DeviceCapabilities capabilities() { return DeviceCapabilities::stream100(); }

    bool open(std::string& outError);
    void close() noexcept;
    [[nodiscard]] bool isOpen() const noexcept { return deviceHandle_ != nullptr; }

    // Send a raw TLV batch wrapped in 'S''M' + CRC-16 + 64-byte padding (IOCTL 0x001E2005)
    bool sendTlvFrame(std::span<const uint8_t> tlvPayload, std::string& outError);

    // Read one 64-byte RX 's''m' frame (IOCTL 0x001E2000) and validate its 8-bit checksum
    bool readRxFrame(hsm01::RxParsedPacket& outPacket, std::string& outError);

    [[nodiscard]] uint32_t maxOutPacketSize() const noexcept { return maxOutPkt_; }
    [[nodiscard]] uint32_t maxInPacketSize() const noexcept  { return maxInPkt_; }
    [[nodiscard]] const std::string& devicePath() const noexcept { return devicePath_; }

private:
    void* deviceHandle_ = nullptr; // HANDLE
    uint32_t maxOutPkt_ = 64;
    uint32_t maxInPkt_  = 64;
    std::string devicePath_;
};

} // namespace osc::hsm
