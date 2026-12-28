#include "hsm/stream200_xlr.hpp"

#ifndef _WIN32

#include <libusb.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace osc::hsm {

namespace {
constexpr unsigned int kUsbTimeoutMs = 2000;
} // namespace

Stream200XlrWinUsb::~Stream200XlrWinUsb() { close(); }

uint8_t Stream200XlrWinUsb::nextUniqueId() noexcept {
    uint8_t v = ++seqCounter_;
    if (v == 0) v = ++seqCounter_;
    return v;
}

bool Stream200XlrWinUsb::isOpen() const noexcept {
    return winUsbHandle_ != nullptr;
}

void Stream200XlrWinUsb::close() noexcept {
    std::lock_guard<std::mutex> lk(ioMutex_);
    if (winUsbHandle_) {
        auto* handle = static_cast<libusb_device_handle*>(winUsbHandle_);
        libusb_release_interface(handle, kHsm02InterfaceNumber);
        libusb_close(handle);
        winUsbHandle_ = nullptr;
    }
    if (deviceHandle_) {
        libusb_exit(static_cast<libusb_context*>(deviceHandle_));
        deviceHandle_ = nullptr;
    }
    info_ = {};
}

bool Stream200XlrWinUsb::open(std::string& outError) {
    close();
    std::lock_guard<std::mutex> lk(ioMutex_);

    libusb_context* ctx = nullptr;
    int rc = libusb_init(&ctx);
    if (rc != 0 || !ctx) {
        outError = std::format("libusb_init echoue: {}", libusb_strerror(static_cast<libusb_error>(rc)));
        return false;
    }
    deviceHandle_ = ctx;

    libusb_device_handle* handle = libusb_open_device_with_vid_pid(ctx, kVendorIdHercules, kProductIdStream200Xlr);
    if (!handle) {
        outError = "Hercules Stream 200 XLR (06F8:E054) non detecte via libusb-1.0 (verifiez les regles udev sous Linux).";
        libusb_exit(ctx);
        deviceHandle_ = nullptr;
        return false;
    }

    if (libusb_kernel_driver_active(handle, kHsm02InterfaceNumber) == 1) {
        libusb_detach_kernel_driver(handle, kHsm02InterfaceNumber);
    }

    rc = libusb_claim_interface(handle, kHsm02InterfaceNumber);
    if (rc != 0) {
        outError = std::format("libusb_claim_interface(IF 3) echoue: {}", libusb_strerror(static_cast<libusb_error>(rc)));
        libusb_close(handle);
        libusb_exit(ctx);
        deviceHandle_ = nullptr;
        return false;
    }

    rc = libusb_set_interface_alt_setting(handle, kHsm02InterfaceNumber, kHsm02AltSettingActive);
    if (rc != 0) {
        outError = std::format("libusb_set_interface_alt_setting(IF 3, Alt 1) echoue: {}", libusb_strerror(static_cast<libusb_error>(rc)));
        libusb_release_interface(handle, kHsm02InterfaceNumber);
        libusb_close(handle);
        libusb_exit(ctx);
        deviceHandle_ = nullptr;
        return false;
    }

    // Vendor Control IN handshake (bmRequestType=0xC1, wIndex=3)
    uint8_t verBuf[2]{};
    rc = libusb_control_transfer(handle, 0xC1, 0x10, 0x0000, kHsm02InterfaceNumber, verBuf, sizeof(verBuf), kUsbTimeoutMs);
    if (rc < 2 || verBuf[0] != 0x01) {
        outError = "Handshake version protocole HSM02 invalide via libusb.";
        libusb_release_interface(handle, kHsm02InterfaceNumber);
        libusb_close(handle);
        libusb_exit(ctx);
        deviceHandle_ = nullptr;
        return false;
    }

    uint32_t maxTx = 2048, maxRx = 2048;
    libusb_control_transfer(handle, 0xC1, 0x01, 0x0000, kHsm02InterfaceNumber,
                            reinterpret_cast<uint8_t*>(&maxTx), sizeof(maxTx), kUsbTimeoutMs);
    libusb_control_transfer(handle, 0xC1, 0x01, 0x0001, kHsm02InterfaceNumber,
                            reinterpret_cast<uint8_t*>(&maxRx), sizeof(maxRx), kUsbTimeoutMs);

    winUsbHandle_ = handle;
    info_.protocolVersionMajor = verBuf[0];
    info_.protocolVersionMinor = verBuf[1];
    info_.maxTxBufferSize = std::clamp<uint32_t>(maxTx, 512, 8192);
    info_.maxRxBufferSize = std::clamp<uint32_t>(maxRx, 512, 8192);
    info_.devicePath = "libusb://06f8:e054/if3";
    return true;
}

bool Stream200XlrWinUsb::transact(std::span<const uint8_t> txPacket,
                                  std::vector<uint8_t>& rxPacket,
                                  std::string& outError) {
    std::lock_guard<std::mutex> lk(ioMutex_);
    if (!winUsbHandle_) {
        outError = "Peripherique non ouvert.";
        return false;
    }
    auto* handle = static_cast<libusb_device_handle*>(winUsbHandle_);

    int written = 0;
    int rc = libusb_bulk_transfer(handle, kHsm02EpOutBulk,
                                  const_cast<unsigned char*>(txPacket.data()),
                                  static_cast<int>(txPacket.size()), &written, kUsbTimeoutMs);
    if (rc != 0 || written != static_cast<int>(txPacket.size())) {
        outError = std::format("libusb bulk OUT echoue: {}", libusb_strerror(static_cast<libusb_error>(rc)));
        return false;
    }

    const size_t rxCap = std::max<size_t>(info_.maxRxBufferSize, 512);
    rxPacket.resize(rxCap);
    int readBytes = 0;
    rc = libusb_bulk_transfer(handle, kHsm02EpInBulk,
                              rxPacket.data(), static_cast<int>(rxPacket.size()), &readBytes, kUsbTimeoutMs);
    if (rc != 0) {
        outError = std::format("libusb bulk IN echoue: {}", libusb_strerror(static_cast<libusb_error>(rc)));
        return false;
    }
    rxPacket.resize(static_cast<size_t>(std::max(0, readBytes)));
    return true;
}

bool Stream200XlrWinUsb::pollRawInput(std::vector<uint8_t>& outPayload, std::string& outError) {
    Hsm02PacketHeader req{};
    req.totalSize = sizeof(Hsm02PacketHeader);
    req.direction = 0x01;
    req.cmdId     = static_cast<uint8_t>(Hsm02Cmd::GetDeviceInput);
    req.uniqueId  = nextUniqueId();

    const auto txSpan = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&req), sizeof(req));
    if (!transact(txSpan, rxScratch_, outError)) return false;
    if (rxScratch_.size() < sizeof(Hsm02PacketHeader)) {
        outError = "Reponse cmdId=0x01 trop courte.";
        return false;
    }
    outPayload.assign(rxScratch_.begin() + static_cast<std::ptrdiff_t>(sizeof(Hsm02PacketHeader)), rxScratch_.end());
    return true;
}

bool Stream200XlrWinUsb::setLeds(uint32_t mask, uint32_t solidOn, uint32_t blink, std::string& outError) {
    Hsm02LedBrightnessPacket pkt{};
    pkt.header.totalSize = sizeof(pkt);
    pkt.header.direction = 0x01;
    pkt.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::SetLedAndBrightness);
    pkt.header.uniqueId  = nextUniqueId();
    pkt.flags            = 0x01;
    pkt.ledsMask         = mask;
    pkt.ledsStatus       = solidOn & ~blink;
    pkt.ledsBlinkStatus  = blink;
    return transact(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt)), rxScratch_, outError);
}

bool Stream200XlrWinUsb::setScreenBrightness(uint32_t level, std::string& outError) {
    Hsm02LedBrightnessPacket pkt{};
    pkt.header.totalSize = sizeof(pkt);
    pkt.header.direction = 0x01;
    pkt.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::SetLedAndBrightness);
    pkt.header.uniqueId  = nextUniqueId();
    pkt.flags            = 0x02;
    pkt.screenBrightness = level;
    return transact(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt)), rxScratch_, outError);
}

bool Stream200XlrWinUsb::setMicDsp(const Hsm02MicDspPacket& settings, std::string& outError) {
    Hsm02MicDspPacket pkt = settings;
    pkt.header.totalSize = sizeof(pkt);
    pkt.header.direction = 0x01;
    pkt.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::SetDeviceMicSettings);
    pkt.header.uniqueId  = nextUniqueId();
    return transact(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt)), rxScratch_, outError);
}

bool Stream200XlrWinUsb::setAudioMixer(const Hsm02AudioMixerPacket& settings, std::string& outError) {
    Hsm02AudioMixerPacket pkt = settings;
    pkt.header.totalSize = sizeof(pkt);
    pkt.header.direction = 0x01;
    pkt.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::SetDeviceAudioMixer);
    pkt.header.uniqueId  = nextUniqueId();
    return transact(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt)), rxScratch_, outError);
}

float Stream200XlrWinUsb::percentToMixerDb(float percent0to100) noexcept {
    if (percent0to100 < 0.15f) return -120.0f;
    const double clamped = std::clamp(static_cast<double>(percent0to100), 0.15, 100.0);
    return static_cast<float>(12.125 * std::log2(clamped / 100.0));
}

bool Stream200XlrWinUsb::setMixerChannelVolume(uint8_t channelIndex, float percent0to100, std::string& outError) {
    if (channelIndex > 22) { outError = "Canal mixeur invalide"; return false; }
    Hsm02AudioMixerPacket pkt{};
    pkt.flags      = 0x02u;
    pkt.volumeMask = (1u << channelIndex);
    pkt.volumeInDb = percentToMixerDb(percent0to100);
    return setAudioMixer(pkt, outError);
}

bool Stream200XlrWinUsb::setMixerChannelMute(uint8_t channelIndex, bool muted, std::string& outError) {
    if (channelIndex > 22) { outError = "Canal mixeur invalide"; return false; }
    Hsm02AudioMixerPacket pkt{};
    pkt.flags      = 0x04u;
    pkt.muteMask   = (1u << channelIndex);
    pkt.muteStatus = muted ? (1u << channelIndex) : 0u;
    return setAudioMixer(pkt, outError);
}

bool Stream200XlrWinUsb::setMixerSwitches(uint32_t switchMask, uint32_t switchState, std::string& outError) {
    Hsm02AudioMixerPacket pkt{};
    pkt.flags       = 0x01u;
    pkt.switchMask  = switchMask;
    pkt.switchState = switchState;
    return setAudioMixer(pkt, outError);
}

bool Stream200XlrWinUsb::setPageAndMode(uint8_t page1Based, uint8_t mode1Based, std::string& outError) {
    Hsm02ScreenHeader hdr{};
    hdr.header.totalSize = sizeof(Hsm02ScreenHeader);
    hdr.header.direction = 0x01;
    hdr.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::ScreenControl);
    hdr.header.uniqueId  = nextUniqueId();
    uint32_t flags = 0, pageMode = 0;
    if (page1Based > 0) { flags |= 0x10u; pageMode = static_cast<uint32_t>(page1Based - 1u); }
    if (mode1Based > 0) { flags |= 0x200u; pageMode |= (static_cast<uint32_t>(mode1Based - 1u) << 8); }
    hdr.flags = flags;
    hdr.pageAndMode = pageMode;
    return transact(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&hdr), sizeof(hdr)), rxScratch_, outError);
}

bool Stream200XlrWinUsb::enableScreenRefresh(bool enable, std::string& outError) {
    Hsm02ScreenHeader hdr{};
    hdr.header.totalSize = sizeof(Hsm02ScreenHeader);
    hdr.header.direction = 0x01;
    hdr.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::ScreenControl);
    hdr.header.uniqueId  = nextUniqueId();
    hdr.flags            = enable ? 0x03u : 0x01u;
    return transact(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&hdr), sizeof(hdr)), rxScratch_, outError);
}

bool Stream200XlrWinUsb::writeFrameRgb565(std::span<const uint8_t> rgb565Frame, std::string& outError) {
    if (rgb565Frame.size() != kLcdFrameBytesRgb565) {
        outError = "Taille framebuffer invalide (attendu 261120 octets).";
        return false;
    }
    const uint32_t maxPkt = std::max<uint32_t>(info_.maxTxBufferSize, 512);
    const uint32_t maxChunk = (maxPkt > sizeof(Hsm02ScreenHeader))
        ? (maxPkt - static_cast<uint32_t>(sizeof(Hsm02ScreenHeader))) : 448u;
    const uint8_t frameUid = nextUniqueId();
    txScratch_.reserve(sizeof(Hsm02ScreenHeader) + maxChunk);

    uint32_t offset = 0;
    while (offset < kLcdFrameBytesRgb565) {
        const uint32_t remaining = kLcdFrameBytesRgb565 - offset;
        const uint32_t chunkLen  = std::min(remaining, maxChunk);

        Hsm02ScreenHeader hdr{};
        hdr.header.totalSize = static_cast<uint32_t>(sizeof(Hsm02ScreenHeader)) + chunkLen;
        hdr.header.direction = 0x01;
        hdr.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::ScreenControl);
        hdr.header.uniqueId  = frameUid;
        hdr.flags            = 0x05u;
        hdr.byteOffset       = offset;
        hdr.remainingBytes   = remaining - chunkLen;
        hdr.chunkLen         = chunkLen;

        txScratch_.resize(sizeof(Hsm02ScreenHeader) + chunkLen);
        std::memcpy(txScratch_.data(), &hdr, sizeof(Hsm02ScreenHeader));
        std::memcpy(txScratch_.data() + sizeof(Hsm02ScreenHeader), rgb565Frame.data() + offset, chunkLen);

        if (!transact(txScratch_, rxScratch_, outError)) return false;
        offset += chunkLen;
    }
    return true;
}

} // namespace osc::hsm

#endif // !_WIN32
