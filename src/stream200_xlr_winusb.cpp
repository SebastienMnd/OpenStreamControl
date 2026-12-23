#include "hsm/stream200_xlr.hpp"

#include <windows.h>
#include <setupapi.h>
#include <winusb.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace osc::hsm {

namespace {

// {2F8F6C67-09AD-4F77-AF58-3612A4697378} — Hercules Stream 200 XLR Control (IF 3 WinUSB)
constexpr GUID kGuidStream200Control = {
    0x2F8F6C67, 0x09AD, 0x4F77,
    { 0xAF, 0x58, 0x36, 0x12, 0xA4, 0x69, 0x73, 0x78 }
};

constexpr ULONG kBulkTimeoutMs = 5000;

std::string win32ErrorString(DWORD err) {
    char* msgBuf = nullptr;
    const DWORD len = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        err,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&msgBuf),
        0,
        nullptr
    );
    std::string out = (len > 0 && msgBuf) ? std::string(msgBuf, len) : std::format("Win32 error {}", err);
    if (msgBuf) LocalFree(msgBuf);
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n')) out.pop_back();
    return std::format("{} (code={})", out, err);
}

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

bool findStream200ControlPath(std::wstring& outPath, std::string& outError) {
    HDEVINFO devInfo = SetupDiGetClassDevsW(
        &kGuidStream200Control,
        nullptr,
        nullptr,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
    );
    if (devInfo == INVALID_HANDLE_VALUE) {
        outError = "SetupDiGetClassDevsW failed: " + win32ErrorString(GetLastError());
        return false;
    }

    SP_DEVICE_INTERFACE_DATA ifData{};
    ifData.cbSize = sizeof(SP_DEVICE_INTERFACE_DATA);

    bool found = false;
    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &kGuidStream200Control, idx, &ifData); ++idx) {
        DWORD requiredSize = 0;
        SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, nullptr, 0, &requiredSize, nullptr);
        if (requiredSize == 0) continue;

        std::vector<uint8_t> detailBuf(requiredSize);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

        if (SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, detail, requiredSize, nullptr, nullptr)) {
            std::wstring candidate(detail->DevicePath);
            // Match VID_06F8 & PID_E054 case-insensitively
            std::wstring lower = candidate;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
            if (lower.find(L"vid_06f8") != std::wstring::npos &&
                lower.find(L"pid_e054") != std::wstring::npos) {
                outPath = std::move(candidate);
                found = true;
                break;
            }
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    if (!found) {
        outError = "Hercules Stream 200 XLR (VID_06F8&PID_E054, IF 3 WinUSB) introuvable. Verifiez le branchement USB.";
    }
    return found;
}

} // namespace

Stream200XlrWinUsb::~Stream200XlrWinUsb() {
    close();
}

bool Stream200XlrWinUsb::open(std::string& outError) {
    std::lock_guard<std::mutex> lock(ioMutex_);
    if (winUsbHandle_ != nullptr) return true;

    std::wstring devPathW;
    if (!findStream200ControlPath(devPathW, outError)) {
        return false;
    }

    HANDLE hDev = CreateFileW(
        devPathW.c_str(),
        GENERIC_WRITE | GENERIC_READ,
        FILE_SHARE_WRITE | FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
        nullptr
    );
    if (hDev == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        outError = "CreateFileW impossible sur l'interface WinUSB (" + win32ErrorString(err) +
                   "). Assurez-vous que Hercules Stream-control.exe est bien ferme.";
        return false;
    }

    WINUSB_INTERFACE_HANDLE hUsb = nullptr;
    if (!WinUsb_Initialize(hDev, &hUsb)) {
        const DWORD err = GetLastError();
        CloseHandle(hDev);
        outError = "WinUsb_Initialize a echoue: " + win32ErrorString(err);
        return false;
    }

    // Activate Alternate Setting 1 (exposes Bulk OUT EP 0x01 and Bulk IN EP 0x81)
    if (!WinUsb_SetCurrentAlternateSetting(hUsb, kHsm02AltSettingActive)) {
        const DWORD err = GetLastError();
        WinUsb_Free(hUsb);
        CloseHandle(hDev);
        outError = "WinUsb_SetCurrentAlternateSetting(1) a echoue: " + win32ErrorString(err);
        return false;
    }

    // Configure 5000 ms timeout on both Bulk pipes
    ULONG timeoutMs = kBulkTimeoutMs;
    WinUsb_SetPipePolicy(hUsb, kHsm02EpOutBulk, PIPE_TRANSFER_TIMEOUT, sizeof(timeoutMs), &timeoutMs);
    WinUsb_SetPipePolicy(hUsb, kHsm02EpInBulk, PIPE_TRANSFER_TIMEOUT, sizeof(timeoutMs), &timeoutMs);

    deviceHandle_ = hDev;
    winUsbHandle_ = hUsb;
    info_ = {};
    info_.devicePath = wideToUtf8(devPathW);

    if (!performEp0Handshake(outError)) {
        WinUsb_Free(hUsb);
        CloseHandle(hDev);
        deviceHandle_ = nullptr;
        winUsbHandle_ = nullptr;
        return false;
    }

    // Wake LCD out of Splash Screen mode after a cold USB plug-in (cmdId=0x08, flags=0x210)
    // Done outside ioMutex_? No, we hold ioMutex_ here, so release before calling public methods or call after!
    return true;
}

void Stream200XlrWinUsb::close() noexcept {
    std::lock_guard<std::mutex> lock(ioMutex_);
    if (winUsbHandle_ != nullptr) {
        WinUsb_Free(static_cast<WINUSB_INTERFACE_HANDLE>(winUsbHandle_));
        winUsbHandle_ = nullptr;
    }
    if (deviceHandle_ != nullptr && deviceHandle_ != INVALID_HANDLE_VALUE) {
        CloseHandle(static_cast<HANDLE>(deviceHandle_));
        deviceHandle_ = nullptr;
    }
}

bool Stream200XlrWinUsb::isOpen() const noexcept {
    std::lock_guard<std::mutex> lock(ioMutex_);
    return winUsbHandle_ != nullptr;
}

uint8_t Stream200XlrWinUsb::nextUniqueId() noexcept {
    uint8_t v = ++seqCounter_;
    if (v == 0) v = ++seqCounter_; // Rolling 0x01..0xFF, never 0x00
    return v;
}

bool Stream200XlrWinUsb::controlInVendor(uint8_t bRequest,
                                         uint16_t wValue,
                                         std::span<uint8_t> outBuf,
                                         std::string& outError) {
    WINUSB_SETUP_PACKET setup{};
    setup.RequestType = 0xC1; // Device-to-Host | Vendor | Interface
    setup.Request     = bRequest;
    setup.Value       = wValue;
    setup.Index       = kHsm02InterfaceNumber;
    setup.Length      = static_cast<USHORT>(outBuf.size());

    ULONG transferred = 0;
    if (!WinUsb_ControlTransfer(
            static_cast<WINUSB_INTERFACE_HANDLE>(winUsbHandle_),
            setup,
            outBuf.data(),
            static_cast<ULONG>(outBuf.size()),
            &transferred,
            nullptr)) {
        outError = std::format("EP0 Control IN (bReq=0x{:02X}, wVal={}) echoue: {}",
                               bRequest, wValue, win32ErrorString(GetLastError()));
        return false;
    }
    if (transferred != outBuf.size()) {
        outError = std::format("EP0 Control IN (bReq=0x{:02X}) longueur inattendue: {} / {}",
                               bRequest, transferred, outBuf.size());
        return false;
    }
    return true;
}

bool Stream200XlrWinUsb::performEp0Handshake(std::string& outError) {
    std::array<uint8_t, 2> ver{};
    if (!controlInVendor(0x10, 0x0000, ver, outError)) return false;

    info_.protocolVersionMajor = ver[0];
    info_.protocolVersionMinor = ver[1];
    if (info_.protocolVersionMajor != 0x01) {
        outError = std::format("Version protocole HSM02 non supportee: {}.{}",
                               info_.protocolVersionMajor, info_.protocolVersionMinor);
        return false;
    }

    std::array<uint8_t, 4> txBufBytes{};
    if (!controlInVendor(0x01, 0x0000, txBufBytes, outError)) return false;
    std::memcpy(&info_.maxTxBufferSize, txBufBytes.data(), sizeof(uint32_t));

    std::array<uint8_t, 4> rxBufBytes{};
    if (!controlInVendor(0x01, 0x0001, rxBufBytes, outError)) return false;
    std::memcpy(&info_.maxRxBufferSize, rxBufBytes.data(), sizeof(uint32_t));

    // Safe fallback if firmware reports 0
    if (info_.maxTxBufferSize == 0) info_.maxTxBufferSize = 4096;
    if (info_.maxRxBufferSize == 0) info_.maxRxBufferSize = 512;

    return true;
}

bool Stream200XlrWinUsb::transact(std::span<const uint8_t> txPacket,
                                  std::vector<uint8_t>& rxPacket,
                                  std::string& outError) {
    std::lock_guard<std::mutex> lock(ioMutex_);
    if (winUsbHandle_ == nullptr) {
        outError = "Peripherique non ouvert.";
        return false;
    }

    auto* hUsb = static_cast<WINUSB_INTERFACE_HANDLE>(winUsbHandle_);

    ULONG written = 0;
    if (!WinUsb_WritePipe(
            hUsb,
            kHsm02EpOutBulk,
            const_cast<PUCHAR>(txPacket.data()),
            static_cast<ULONG>(txPacket.size()),
            &written,
            nullptr)) {
        outError = "WinUsb_WritePipe(EP 0x01) echoue: " + win32ErrorString(GetLastError());
        return false;
    }
    if (written != txPacket.size()) {
        outError = std::format("WinUsb_WritePipe ecriture incomplete: {} / {}", written, txPacket.size());
        return false;
    }

    const size_t rxCap = std::max<size_t>(info_.maxRxBufferSize, 512);
    rxPacket.resize(rxCap);
    ULONG readBytes = 0;
    if (!WinUsb_ReadPipe(
            hUsb,
            kHsm02EpInBulk,
            rxPacket.data(),
            static_cast<ULONG>(rxPacket.size()),
            &readBytes,
            nullptr)) {
        outError = "WinUsb_ReadPipe(EP 0x81) echoue: " + win32ErrorString(GetLastError());
        return false;
    }
    rxPacket.resize(readBytes);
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
        outError = std::format("Reponse cmdId=0x01 trop courte ({} octets).", rxScratch_.size());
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

    std::vector<uint8_t> rx;
    const auto txSpan = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt));
    return transact(txSpan, rx, outError);
}

bool Stream200XlrWinUsb::setScreenBrightness(uint32_t level, std::string& outError) {
    Hsm02LedBrightnessPacket pkt{};
    pkt.header.totalSize = sizeof(pkt);
    pkt.header.direction = 0x01;
    pkt.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::SetLedAndBrightness);
    pkt.header.uniqueId  = nextUniqueId();
    pkt.flags            = 0x02;
    pkt.screenBrightness = level;

    std::vector<uint8_t> rx;
    const auto txSpan = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt));
    return transact(txSpan, rx, outError);
}

bool Stream200XlrWinUsb::setMicDsp(const Hsm02MicDspPacket& settings, std::string& outError) {
    Hsm02MicDspPacket pkt = settings;
    pkt.header.totalSize = sizeof(pkt);
    pkt.header.direction = 0x01;
    pkt.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::SetDeviceMicSettings);
    pkt.header.uniqueId  = nextUniqueId();

    std::vector<uint8_t> rx;
    const auto txSpan = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt));
    return transact(txSpan, rx, outError);
}

bool Stream200XlrWinUsb::setAudioMixer(const Hsm02AudioMixerPacket& settings, std::string& outError) {
    Hsm02AudioMixerPacket pkt = settings;
    pkt.header.totalSize = sizeof(pkt);
    pkt.header.direction = 0x01;
    pkt.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::SetDeviceAudioMixer);
    pkt.header.uniqueId  = nextUniqueId();

    std::vector<uint8_t> rx;
    const auto txSpan = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt));
    return transact(txSpan, rx, outError);
}

float Stream200XlrWinUsb::percentToMixerDb(float percent0to100) noexcept {
    if (percent0to100 < 0.15f) return -120.0f;
    const double clamped = std::clamp(static_cast<double>(percent0to100), 0.15, 100.0);
    return static_cast<float>(12.125 * std::log2(clamped / 100.0));
}

bool Stream200XlrWinUsb::setMixerChannelVolume(uint8_t channelIndex, float percent0to100, std::string& outError) {
    if (channelIndex > 22) {
        outError = std::format("Index canal mixeur invalide: {} (attendu 0..22).", channelIndex);
        return false;
    }
    Hsm02AudioMixerPacket pkt{};
    pkt.flags      = 0x02u; // Volume update
    pkt.volumeMask = (1u << channelIndex);
    pkt.volumeInDb = percentToMixerDb(percent0to100);
    return setAudioMixer(pkt, outError);
}

bool Stream200XlrWinUsb::setMixerChannelMute(uint8_t channelIndex, bool muted, std::string& outError) {
    if (channelIndex > 22) {
        outError = std::format("Index canal mixeur invalide: {} (attendu 0..22).", channelIndex);
        return false;
    }
    Hsm02AudioMixerPacket pkt{};
    pkt.flags      = 0x04u; // Mute update
    pkt.muteMask   = (1u << channelIndex);
    pkt.muteStatus = muted ? (1u << channelIndex) : 0u;
    return setAudioMixer(pkt, outError);
}

bool Stream200XlrWinUsb::setMixerSwitches(uint32_t switchMask, uint32_t switchState, std::string& outError) {
    Hsm02AudioMixerPacket pkt{};
    pkt.flags       = 0x01u; // Switches update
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

    uint32_t flags = 0;
    uint32_t pageMode = 0;
    if (page1Based > 0) {
        flags |= 0x10u;
        pageMode = static_cast<uint32_t>(page1Based - 1u);
    }
    if (mode1Based > 0) {
        flags |= 0x200u;
        pageMode |= (static_cast<uint32_t>(mode1Based - 1u) << 8);
    }
    hdr.flags       = flags;
    hdr.pageAndMode = pageMode;

    std::vector<uint8_t> rx;
    const auto txSpan = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&hdr), sizeof(hdr));
    return transact(txSpan, rx, outError);
}

bool Stream200XlrWinUsb::enableScreenRefresh(bool enable, std::string& outError) {
    Hsm02ScreenHeader hdr{};
    hdr.header.totalSize = sizeof(Hsm02ScreenHeader);
    hdr.header.direction = 0x01;
    hdr.header.cmdId     = static_cast<uint8_t>(Hsm02Cmd::ScreenControl);
    hdr.header.uniqueId  = nextUniqueId();
    hdr.flags            = enable ? 0x03u : 0x01u; // 0x03 = Enable/Commit refresh, 0x01 = Disable refresh

    std::vector<uint8_t> rx;
    const auto txSpan = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&hdr), sizeof(hdr));
    return transact(txSpan, rx, outError);
}

bool Stream200XlrWinUsb::writeFrameRgb565(std::span<const uint8_t> rgb565Frame, std::string& outError) {
    if (rgb565Frame.size() != kLcdFrameBytesRgb565) {
        outError = std::format("Taille framebuffer invalide: {} octets (attendu {} = 480x272x2).",
                               rgb565Frame.size(), kLcdFrameBytesRgb565);
        return false;
    }

    const uint32_t maxPkt = std::max<uint32_t>(info_.maxTxBufferSize, 512);
    const uint32_t maxChunk = (maxPkt > sizeof(Hsm02ScreenHeader))
        ? (maxPkt - static_cast<uint32_t>(sizeof(Hsm02ScreenHeader)))
        : 448u;

    // HSM02_WriteNewFrame uses ONE single uniqueId across all chunks of a frame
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
        hdr.flags            = 0x05; // WriteNewFrame (480x272 RGB565)
        hdr.byteOffset       = offset;
        hdr.remainingBytes   = remaining - chunkLen;
        hdr.chunkLen         = chunkLen;

        txScratch_.resize(sizeof(Hsm02ScreenHeader) + chunkLen);
        std::memcpy(txScratch_.data(), &hdr, sizeof(Hsm02ScreenHeader));
        std::memcpy(txScratch_.data() + sizeof(Hsm02ScreenHeader), rgb565Frame.data() + offset, chunkLen);

        if (!transact(txScratch_, rxScratch_, outError)) {
            return false;
        }
        offset += chunkLen;
    }

    // Disable MCU's internal UI renderer (flags=0x01) so our RGB565 framebuffer stays on screen permanently
    return enableScreenRefresh(false, outError);
}

} // namespace osc::hsm
