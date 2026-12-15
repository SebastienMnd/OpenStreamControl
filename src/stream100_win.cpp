#include "hsm/stream100.hpp"

#include <windows.h>
#include <setupapi.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

namespace osc::hsm {

namespace {

// {ABEE8C27-397B-409D-B6DC-6161CA409D8D} — HercStreamMixDevice.sys (Stream 100 / HSM01)
constexpr GUID kGuidStream100 = {
    0xABEE8C27, 0x397B, 0x409D,
    { 0xB6, 0xDC, 0x61, 0x61, 0xCA, 0x40, 0x9D, 0x8D }
};

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

bool findStream100Path(std::wstring& outPath, std::string& outError) {
    HDEVINFO devInfo = SetupDiGetClassDevsW(
        &kGuidStream100,
        nullptr,
        nullptr,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
    );
    if (devInfo == INVALID_HANDLE_VALUE) {
        outError = std::format("SetupDiGetClassDevsW (Stream 100) echoue (code={}).", GetLastError());
        return false;
    }

    SP_DEVICE_INTERFACE_DATA ifData{};
    ifData.cbSize = sizeof(SP_DEVICE_INTERFACE_DATA);

    bool found = false;
    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &kGuidStream100, idx, &ifData); ++idx) {
        DWORD reqSize = 0;
        SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, nullptr, 0, &reqSize, nullptr);
        if (reqSize == 0) continue;

        std::vector<uint8_t> buf(reqSize);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

        if (SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, detail, reqSize, nullptr, nullptr)) {
            std::wstring cand(detail->DevicePath);
            std::wstring lower = cand;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
            if (lower.find(L"vid_06f8") != std::wstring::npos &&
                lower.find(L"pid_e053") != std::wstring::npos) {
                outPath = std::move(cand);
                found = true;
                break;
            }
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    if (!found) {
        outError = "Hercules Stream 100 (VID_06F8&PID_E053) introuvable.";
    }
    return found;
}

// Reflected CRC-16 table for polynomial 0x8005 (reflected = 0xA001), init 0x0000
constexpr std::array<uint16_t, 256> makeCrc16Table() noexcept {
    std::array<uint16_t, 256> tbl{};
    for (uint16_t i = 0; i < 256; ++i) {
        uint16_t crc = i;
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 1u) crc = static_cast<uint16_t>((crc >> 1) ^ 0xA001u);
            else          crc = static_cast<uint16_t>(crc >> 1);
        }
        tbl[i] = crc;
    }
    return tbl;
}

constexpr auto kCrc16Table = makeCrc16Table();

} // namespace

namespace hsm01 {

uint16_t computeTxCrc16(std::span<const uint8_t> frame) noexcept {
    if (frame.size() < 6) return 0;
    uint16_t crc = 0x0000u;
    auto feed = [&](uint8_t b) noexcept {
        crc = static_cast<uint16_t>((crc >> 8) ^ kCrc16Table[(crc ^ b) & 0xFFu]);
    };
    // Bytes [0..3] ('S', 'M', lenLo, lenHi), skip [4..5] (CRC field itself), then [6..len-1]
    for (size_t i = 0; i < 4; ++i) feed(frame[i]);
    for (size_t i = 6; i < frame.size(); ++i) feed(frame[i]);
    return crc;
}

std::vector<uint8_t> buildTxFrame(std::span<const uint8_t> tlvPayload, size_t padMultiple) {
    const size_t logicalLen = 6 + tlvPayload.size();
    const size_t paddedLen = (padMultiple > 0)
        ? ((logicalLen + padMultiple - 1) / padMultiple) * padMultiple
        : logicalLen;

    std::vector<uint8_t> frame(paddedLen, 0x00u);
    frame[0] = 0x53u; // 'S'
    frame[1] = 0x4Du; // 'M'
    frame[2] = static_cast<uint8_t>(logicalLen & 0xFFu);
    frame[3] = static_cast<uint8_t>((logicalLen >> 8) & 0xFFu);

    if (!tlvPayload.empty()) {
        std::memcpy(frame.data() + 6, tlvPayload.data(), tlvPayload.size());
    }

    const uint16_t crc = computeTxCrc16(std::span<const uint8_t>(frame.data(), logicalLen));
    frame[4] = static_cast<uint8_t>(crc & 0xFFu);
    frame[5] = static_cast<uint8_t>((crc >> 8) & 0xFFu);
    return frame;
}

bool validateRxFrame(std::span<const uint8_t> rxFrame) noexcept {
    if (rxFrame.size() < 7) return false;
    if (rxFrame[0] != 0x73u || rxFrame[1] != 0x6Du) return false; // "sm"
    const size_t len = rxFrame[2];
    if (len < 7 || len > rxFrame.size()) return false;

    uint8_t sum = 0;
    for (size_t i = 0; i < len; ++i) {
        sum = static_cast<uint8_t>(sum + rxFrame[i]);
    }
    return sum == 0x00u;
}

bool parseRxFrame(std::span<const uint8_t> rxFrame, RxParsedPacket& out) noexcept {
    if (!validateRxFrame(rxFrame)) return false;
    const size_t len = rxFrame[2];
    out.packetId   = rxFrame[4];
    out.flags      = rxFrame[5];
    out.packetType = rxFrame[6];
    out.payload.assign(rxFrame.begin() + 7, rxFrame.begin() + static_cast<std::ptrdiff_t>(len));
    return true;
}

} // namespace hsm01

Stream100WinDriver::~Stream100WinDriver() {
    close();
}

bool Stream100WinDriver::open(std::string& outError) {
    if (deviceHandle_ != nullptr) return true;

    std::wstring devPathW;
    if (!findStream100Path(devPathW, outError)) return false;

    HANDLE h = CreateFileW(
        devPathW.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (h == INVALID_HANDLE_VALUE) {
        outError = std::format("CreateFileW (Stream 100) echoue (code={}).", GetLastError());
        return false;
    }

    DWORD returned = 0;
    uint32_t outSz = 64, inSz = 64;
    if (DeviceIoControl(h, hsm01::kIoctlGetMaxOutPkt, nullptr, 0, &outSz, sizeof(outSz), &returned, nullptr) && outSz > 0) {
        maxOutPkt_ = outSz;
    }
    if (DeviceIoControl(h, hsm01::kIoctlGetMaxInPkt, nullptr, 0, &inSz, sizeof(inSz), &returned, nullptr) && inSz > 0) {
        maxInPkt_ = inSz;
    }

    (void)DeviceIoControl(h, hsm01::kIoctlResetPipesA, nullptr, 0, nullptr, 0, &returned, nullptr);
    (void)DeviceIoControl(h, hsm01::kIoctlResetPipesB, nullptr, 0, nullptr, 0, &returned, nullptr);

    deviceHandle_ = h;
    devicePath_   = wideToUtf8(devPathW);
    return true;
}

void Stream100WinDriver::close() noexcept {
    if (deviceHandle_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(deviceHandle_));
        deviceHandle_ = nullptr;
    }
}

bool Stream100WinDriver::sendTlvFrame(std::span<const uint8_t> tlvPayload, std::string& outError) {
    if (deviceHandle_ == nullptr) {
        outError = "Stream 100 non ouvert.";
        return false;
    }
    auto frame = hsm01::buildTxFrame(tlvPayload, maxOutPkt_);
    DWORD bytesRet = 0;
    if (!DeviceIoControl(
            static_cast<HANDLE>(deviceHandle_),
            hsm01::kIoctlWriteBulkOut,
            frame.data(),
            static_cast<DWORD>(frame.size()),
            nullptr,
            0,
            &bytesRet,
            nullptr)) {
        outError = std::format("IOCTL 0x001E2005 (TX Stream 100) echoue (code={}).", GetLastError());
        return false;
    }
    return true;
}

bool Stream100WinDriver::readRxFrame(hsm01::RxParsedPacket& outPacket, std::string& outError) {
    if (deviceHandle_ == nullptr) {
        outError = "Stream 100 non ouvert.";
        return false;
    }
    std::vector<uint8_t> buf(std::max<uint32_t>(maxInPkt_, 64), 0);
    DWORD bytesRet = 0;
    if (!DeviceIoControl(
            static_cast<HANDLE>(deviceHandle_),
            hsm01::kIoctlReadBulkIn,
            nullptr,
            0,
            buf.data(),
            static_cast<DWORD>(buf.size()),
            &bytesRet,
            nullptr)) {
        outError = std::format("IOCTL 0x001E2000 (RX Stream 100) echoue (code={}).", GetLastError());
        return false;
    }
    buf.resize(bytesRet);
    if (!hsm01::parseRxFrame(buf, outPacket)) {
        outError = "Trame RX Stream 100 invalide ou checksum 8 bits incorrect.";
        return false;
    }
    return true;
}

} // namespace osc::hsm
