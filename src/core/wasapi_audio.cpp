#include "osc/wasapi_audio.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>
#include <shellapi.h>
#include <ksmedia.h>
#include <set>
#include <unordered_map>
#endif

namespace osc {

namespace {

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool containsIgnoreCase(std::string_view haystack, std::string_view needle) {
    auto it = std::search(
        haystack.begin(), haystack.end(),
        needle.begin(), needle.end(),
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        });
    return it != haystack.end();
}

bool isVirtualChannelName(std::string_view name) {
    return equalsIgnoreCase(name, "Game") ||
           equalsIgnoreCase(name, "Chat") ||
           equalsIgnoreCase(name, "Music") ||
           equalsIgnoreCase(name, "System") ||
           equalsIgnoreCase(name, "Aux");
}

#ifdef _WIN32
std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

struct ProcessIdentity {
    std::string exeName;     // e.g. "Spotify.exe"
    std::string displayName; // Clean app name without ".exe", e.g. "Spotify"
    std::wstring fullPath;   // Full executable path for real icon extraction
};

std::string base64Encode(const uint8_t* data, size_t len) {
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                           ((i + 1 < len) ? (static_cast<uint32_t>(data[i + 1]) << 8) : 0u) |
                           ((i + 2 < len) ? static_cast<uint32_t>(data[i + 2]) : 0u);
        out.push_back(kTbl[(v >> 18) & 0x3Fu]);
        out.push_back(kTbl[(v >> 12) & 0x3Fu]);
        out.push_back((i + 1 < len) ? kTbl[(v >> 6) & 0x3Fu] : '=');
        out.push_back((i + 2 < len) ? kTbl[v & 0x3Fu] : '=');
    }
    return out;
}

// Extracts real 24x24 BGRA icon from an .exe into a compact 32-bit BMP data URL (cached per path)
std::string extractExeIconDataUrl(const std::wstring& fullPath) {
    if (fullPath.empty()) return {};
    SHFILEINFOW sfi{};
    if (!SHGetFileInfoW(fullPath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) || !sfi.hIcon) {
        return {};
    }
    constexpr int kSz = 24;
    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = kSz;
    bi.bV5Height = kSz; // bottom-up standard BMP
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000u;
    bi.bV5GreenMask = 0x0000FF00u;
    bi.bV5BlueMask  = 0x000000FFu;
    bi.bV5AlphaMask = 0xFF000000u;

    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(memDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    std::string dataUrl;
    if (hBmp && bits) {
        std::memset(bits, 0, kSz * kSz * 4);
        HGDIOBJ old = SelectObject(memDc, hBmp);
        DrawIconEx(memDc, 0, 0, sfi.hIcon, kSz, kSz, 0, nullptr, DI_NORMAL);
        SelectObject(memDc, old);

        // If icon had no alpha channel (legacy 24-bit icon), make non-black pixels opaque
        auto* px = static_cast<uint8_t*>(bits);
        bool anyAlpha = false;
        for (int i = 0; i < kSz * kSz; ++i) {
            if (px[i * 4 + 3] != 0) { anyAlpha = true; break; }
        }
        if (!anyAlpha) {
            for (int i = 0; i < kSz * kSz; ++i) {
                if (px[i * 4 + 0] || px[i * 4 + 1] || px[i * 4 + 2]) px[i * 4 + 3] = 255;
            }
        }

        const uint32_t pixelBytes = kSz * kSz * 4;
        const uint32_t headerBytes = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPV5HEADER);
        std::vector<uint8_t> bmp(headerBytes + pixelBytes);
        BITMAPFILEHEADER bfh{};
        bfh.bfType = 0x4D42; // 'BM'
        bfh.bfOffBits = headerBytes;
        bfh.bfSize = headerBytes + pixelBytes;
        std::memcpy(bmp.data(), &bfh, sizeof(bfh));
        std::memcpy(bmp.data() + sizeof(bfh), &bi, sizeof(bi));
        std::memcpy(bmp.data() + headerBytes, bits, pixelBytes);
        dataUrl = "data:image/bmp;base64," + base64Encode(bmp.data(), bmp.size());
    }
    if (hBmp) DeleteObject(hBmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    DestroyIcon(sfi.hIcon);
    return dataUrl;
}

std::string prettifyStem(std::string stem) {
    if (stem.empty()) return stem;
    if (equalsIgnoreCase(stem, "opera")) return "Opera";
    if (equalsIgnoreCase(stem, "chrome")) return "Google Chrome";
    if (equalsIgnoreCase(stem, "msedge")) return "Microsoft Edge";
    if (equalsIgnoreCase(stem, "firefox")) return "Firefox";
    if (equalsIgnoreCase(stem, "discord")) return "Discord";
    if (equalsIgnoreCase(stem, "spotify")) return "Spotify";
    if (equalsIgnoreCase(stem, "obs64") || equalsIgnoreCase(stem, "obs32")) return "OBS Studio";
    if (equalsIgnoreCase(stem, "vlc")) return "VLC";
    if (equalsIgnoreCase(stem, "valorant-win64-shipping")) return "Valorant";
    if (equalsIgnoreCase(stem, "league of legends")) return "League of Legends";
    stem[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(stem[0])));
    return stem;
}

ProcessIdentity processIdentityFromPid(DWORD pid) {
    if (pid == 0) return {"System", "System"};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) {
        const std::string fallback = "PID_" + std::to_string(pid);
        return {fallback, fallback};
    }
    wchar_t buf[MAX_PATH]{};
    DWORD len = MAX_PATH;
    ProcessIdentity id{"PID_" + std::to_string(pid), "PID_" + std::to_string(pid)};
    if (QueryFullProcessImageNameW(hProc, 0, buf, &len) && len > 0) {
        const std::wstring fullPath(buf, len);
        id.fullPath = fullPath;
        const std::filesystem::path p(fullPath);
        id.exeName = p.filename().string();
        id.displayName = prettifyStem(p.stem().string());

        // Try reading FileDescription / ProductName from executable version info for clean human name
        DWORD dummy = 0;
        const DWORD verSize = GetFileVersionInfoSizeW(fullPath.c_str(), &dummy);
        if (verSize > 0 && verSize < 1024 * 1024) {
            std::vector<uint8_t> verBuf(verSize);
            if (GetFileVersionInfoW(fullPath.c_str(), 0, verSize, verBuf.data())) {
                struct LangCp { WORD lang; WORD cp; };
                LangCp* trans = nullptr;
                UINT transLen = 0;
                if (VerQueryValueW(verBuf.data(), L"\\VarFileInfo\\Translation",
                                   reinterpret_cast<void**>(&trans), &transLen) &&
                    trans && transLen >= sizeof(LangCp)) {
                    wchar_t subBlock[128]{};
                    swprintf_s(subBlock, L"\\StringFileInfo\\%04x%04x\\ProductName", trans[0].lang, trans[0].cp);
                    wchar_t* val = nullptr;
                    UINT valLen = 0;
                    if (VerQueryValueW(verBuf.data(), subBlock, reinterpret_cast<void**>(&val), &valLen) &&
                        val && valLen > 1) {
                        std::string prod = wideToUtf8(std::wstring(val));
                        while (!prod.empty() && (prod.back() == ' ' || prod.back() == '\0')) prod.pop_back();
                        if (!prod.empty() && prod.size() <= 32 && !containsIgnoreCase(prod, "operating system")) {
                            id.displayName = prod;
                        }
                    }
                }
            }
        }
    }
    CloseHandle(hProc);
    return id;
}

// Undocumented Windows 10/11 AudioPolicyConfig interface for per-app output routing (same API as Windows Sound Settings / EarTrumpet)
struct IAudioPolicyConfigFactoryOsc : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE _pad06() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad07() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad08() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad09() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad10() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad11() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad12() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad13() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad14() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad15() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad16() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad17() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad18() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad19() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad20() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad21() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad22() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad23() = 0;
    virtual HRESULT STDMETHODCALLTYPE _pad24() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPersistedDefaultAudioEndpoint(
        UINT32 processId, EDataFlow flow, ERole role, HSTRING deviceId) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPersistedDefaultAudioEndpoint(
        UINT32 processId, EDataFlow flow, ERole role, HSTRING* deviceId) = 0;
    virtual HRESULT STDMETHODCALLTYPE ClearAllPersistedApplicationDefaultEndpoints() = 0;
};

// Win11 / Win10 21H2+: {ab3d4648-e242-459f-b02f-541c70306324}
constexpr IID kIidAudioPolicy21H2 = {0xab3d4648, 0xe242, 0x459f, {0xb0, 0x2f, 0x54, 0x1c, 0x70, 0x30, 0x63, 0x24}};
// Win10 downlevel:     {2a59116d-6c4f-45e0-a74f-707e3fef9258}
constexpr IID kIidAudioPolicyWin10 = {0x2a59116d, 0x6c4f, 0x45e0, {0xa7, 0x4f, 0x70, 0x7e, 0x3f, 0xef, 0x92, 0x58}};

IAudioPolicyConfigFactoryOsc* acquireAudioPolicyFactory() {
    HSTRING className = nullptr;
    constexpr wchar_t kClass[] = L"Windows.Media.Internal.AudioPolicyConfig";
    if (FAILED(WindowsCreateString(kClass, static_cast<UINT32>(wcslen(kClass)), &className))) {
        return nullptr;
    }
    IAudioPolicyConfigFactoryOsc* factory = nullptr;
    HRESULT hr = RoGetActivationFactory(className, kIidAudioPolicy21H2, reinterpret_cast<void**>(&factory));
    if (FAILED(hr) || !factory) {
        factory = nullptr;
        hr = RoGetActivationFactory(className, kIidAudioPolicyWin10, reinterpret_cast<void**>(&factory));
    }
    WindowsDeleteString(className);
    return SUCCEEDED(hr) ? factory : nullptr;
}
#endif

} // namespace

std::string WasapiAudioEngine::canonicalizeEndpointName(std::string_view friendlyName, bool isCapture) {
    // Typical Hercules names: "Music (Hercules Stream 200 XLR)", "Microphone (Hercules Stream 200 XLR)",
    // "Line In (Hercules Stream 200 XLR)", "Chat (Hercules Stream 200 XLR)", etc.
    if (containsIgnoreCase(friendlyName, "microphone") || containsIgnoreCase(friendlyName, "micro")) return "Microphone";
    if (containsIgnoreCase(friendlyName, "line in") || containsIgnoreCase(friendlyName, "line-in")) return "Line-In";
    if (containsIgnoreCase(friendlyName, "optique") || containsIgnoreCase(friendlyName, "optical") || containsIgnoreCase(friendlyName, "s/pdif")) return "Optique";
    if (containsIgnoreCase(friendlyName, "chat")) return "Chat";
    if (containsIgnoreCase(friendlyName, "music")) return "Music";
    if (containsIgnoreCase(friendlyName, "game")) return "Game";
    if (containsIgnoreCase(friendlyName, "system")) return "System";
    if (containsIgnoreCase(friendlyName, "creator")) return "Creator";
    if (containsIgnoreCase(friendlyName, "audience")) return "Audience";
    if (containsIgnoreCase(friendlyName, "aux")) return isCapture ? "Aux In" : "Aux";

    // Fallback: take text before " ("
    if (auto paren = friendlyName.find(" ("); paren != std::string_view::npos && paren > 0) {
        return std::string(friendlyName.substr(0, paren));
    }
    return std::string(friendlyName);
}

struct WasapiAudioEngine::Impl {
#ifdef _WIN32
    struct EndpointHandle {
        std::string canonicalId;
        std::string friendlyName;
        std::wstring deviceId;
        bool isHercules = false;
        bool isCapture = false;
        IMMDevice* device = nullptr;
        IAudioMeterInformation* meter = nullptr;
        IAudioEndpointVolume* volume = nullptr;
        IAudioSessionManager2* sessionMgr = nullptr;

        void release() noexcept {
            if (sessionMgr) { sessionMgr->Release(); sessionMgr = nullptr; }
            if (volume)     { volume->Release();     volume = nullptr; }
            if (meter)      { meter->Release();      meter = nullptr; }
            if (device)     { device->Release();     device = nullptr; }
        }
    };

    std::mutex mtx;
    bool comOwned = false;
    IMMDeviceEnumerator* enumerator = nullptr;
    IAudioPolicyConfigFactoryOsc* policyFactory = nullptr;
    std::vector<EndpointHandle> endpoints;
    std::vector<EndpointHandle> extraRenderEndpoints; // Non-Hercules active render devices (for unassigned apps)
    std::unordered_map<std::wstring, std::string> iconCache;

    // Shared-mode live WASAPI capture monitor for Hercules Microphone (gives real dBFS + 6-band EQ spectrum even when no app records)
    std::atomic<bool> micStop{false};
    std::thread micThread;
    std::atomic<float> micPeak{0.0f};
    std::array<std::atomic<float>, 6> micBands{};

    struct BiquadBp {
        float b0 = 0.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1 = 0.0f, z2 = 0.0f;
        void init(float fc, float fs, float q = 1.4f) noexcept {
            constexpr float kPi = 3.14159265358979323846f;
            const float clampedFc = std::clamp(fc, 20.0f, fs * 0.45f);
            const float w0 = 2.0f * kPi * clampedFc / fs;
            const float alpha = std::sin(w0) / (2.0f * q);
            const float a0 = 1.0f + alpha;
            b0 = alpha / a0;
            b1 = 0.0f;
            b2 = -alpha / a0;
            a1 = (-2.0f * std::cos(w0)) / a0;
            a2 = (1.0f - alpha) / a0;
            z1 = 0.0f;
            z2 = 0.0f;
        }
        inline float process(float x) noexcept {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    void stopMicMonitor() {
        micStop.store(true);
        if (micThread.joinable()) micThread.join();
        micPeak.store(0.0f, std::memory_order_relaxed);
        for (auto& b : micBands) b.store(0.0f, std::memory_order_relaxed);
    }

    void startMicMonitor() {
        stopMicMonitor();
        IMMDevice* micDev = nullptr;
        for (const auto& ep : endpoints) {
            if (ep.isHercules && ep.isCapture && equalsIgnoreCase(ep.canonicalId, "Microphone") && ep.device) {
                micDev = ep.device;
                micDev->AddRef();
                break;
            }
        }
        if (!micDev) return;

        micStop.store(false);
        micThread = std::thread([this, micDev]() {
            const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool coOwned = SUCCEEDED(hrCo);

            IAudioClient* client = nullptr;
            IAudioCaptureClient* capture = nullptr;
            WAVEFORMATEX* wfex = nullptr;

            if (SUCCEEDED(micDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) && client) {
                if (SUCCEEDED(client->GetMixFormat(&wfex)) && wfex) {
                    const REFERENCE_TIME bufDur = 500000; // 50 ms shared-mode buffer
                    if (SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, bufDur, 0, wfex, nullptr))) {
                        if (SUCCEEDED(client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&capture))) && capture) {
                            if (SUCCEEDED(client->Start())) {
                                const float fs = static_cast<float>(wfex->nSamplesPerSec > 0 ? wfex->nSamplesPerSec : 48000);
                                const WORD ch = wfex->nChannels > 0 ? wfex->nChannels : 1;
                                bool isFloat = (wfex->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
                                if (wfex->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wfex->cbSize >= 22) {
                                    const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfex);
                                    isFloat = (ext->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
                                }
                                const bool isPcm16 = !isFloat && (wfex->wBitsPerSample == 16);

                                static constexpr float kCenterHz[6] = {63.0f, 160.0f, 400.0f, 1000.0f, 3200.0f, 10000.0f};
                                std::array<BiquadBp, 6> filters{};
                                for (size_t i = 0; i < 6; ++i) filters[i].init(kCenterHz[i], fs, 1.4f);

                                float smoothPeak = 0.0f;
                                std::array<float, 6> smoothBands{};

                                while (!micStop.load(std::memory_order_relaxed)) {
                                    UINT32 pktFrames = 0;
                                    HRESULT hrNext = capture->GetNextPacketSize(&pktFrames);
                                    if (FAILED(hrNext)) break; // Device unplugged/invalidated

                                    float chunkPeak = 0.0f;
                                    std::array<float, 6> bandSqSum{};
                                    uint32_t totalSamples = 0;

                                    while (pktFrames > 0 && !micStop.load(std::memory_order_relaxed)) {
                                        BYTE* data = nullptr;
                                        UINT32 numFrames = 0;
                                        DWORD flags = 0;
                                        const HRESULT hrBuf = capture->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
                                        if (FAILED(hrBuf)) { pktFrames = 0; break; }

                                        if (numFrames > 0 && data && !(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                                            if (isFloat) {
                                                const float* fptr = reinterpret_cast<const float*>(data);
                                                for (UINT32 f = 0; f < numFrames; ++f) {
                                                    float mono = 0.0f;
                                                    for (WORD c = 0; c < ch; ++c) mono += fptr[f * ch + c];
                                                    mono /= static_cast<float>(ch);
                                                    const float a = std::fabs(mono);
                                                    if (a > chunkPeak) chunkPeak = a;
                                                    for (size_t b = 0; b < 6; ++b) {
                                                        const float y = filters[b].process(mono);
                                                        bandSqSum[b] += y * y;
                                                    }
                                                }
                                                totalSamples += numFrames;
                                            } else if (isPcm16) {
                                                const int16_t* iptr = reinterpret_cast<const int16_t*>(data);
                                                for (UINT32 f = 0; f < numFrames; ++f) {
                                                    float mono = 0.0f;
                                                    for (WORD c = 0; c < ch; ++c) mono += static_cast<float>(iptr[f * ch + c]) / 32768.0f;
                                                    mono /= static_cast<float>(ch);
                                                    const float a = std::fabs(mono);
                                                    if (a > chunkPeak) chunkPeak = a;
                                                    for (size_t b = 0; b < 6; ++b) {
                                                        const float y = filters[b].process(mono);
                                                        bandSqSum[b] += y * y;
                                                    }
                                                }
                                                totalSamples += numFrames;
                                            }
                                        }
                                        capture->ReleaseBuffer(numFrames);
                                        if (FAILED(capture->GetNextPacketSize(&pktFrames))) break;
                                    }

                                    // Fast attack, smooth decay for studio-style metering
                                    smoothPeak = (chunkPeak > smoothPeak) ? chunkPeak : (smoothPeak * 0.80f);
                                    if (smoothPeak < 0.0001f) smoothPeak = 0.0f;
                                    micPeak.store(std::clamp(smoothPeak, 0.0f, 1.0f), std::memory_order_relaxed);

                                    for (size_t b = 0; b < 6; ++b) {
                                        float rms = (totalSamples > 0) ? std::sqrt(bandSqSum[b] / static_cast<float>(totalSamples)) : 0.0f;
                                        // Boost RMS slightly to peak-equivalent scale for clear visual reading
                                        float lvl = std::clamp(rms * 2.2f, 0.0f, 1.0f);
                                        smoothBands[b] = (lvl > smoothBands[b]) ? lvl : (smoothBands[b] * 0.78f);
                                        if (smoothBands[b] < 0.0001f) smoothBands[b] = 0.0f;
                                        micBands[b].store(smoothBands[b], std::memory_order_relaxed);
                                    }

                                    std::this_thread::sleep_for(std::chrono::milliseconds(18));
                                }
                                client->Stop();
                            }
                            capture->Release();
                        }
                    }
                    CoTaskMemFree(wfex);
                }
                client->Release();
            }

            micDev->Release();
            if (coOwned) CoUninitialize();
        });
    }

    void clearEndpoints() {
        stopMicMonitor();
        for (auto& e : endpoints) e.release();
        endpoints.clear();
        for (auto& e : extraRenderEndpoints) e.release();
        extraRenderEndpoints.clear();
    }

    void scanFlow(EDataFlow flow) {
        if (!enumerator) return;
        IMMDeviceCollection* col = nullptr;
        if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col)) || !col) {
            return;
        }
        UINT count = 0;
        col->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* dev = nullptr;
            if (FAILED(col->Item(i, &dev)) || !dev) continue;

            IPropertyStore* props = nullptr;
            std::string friendly = "(inconnu)";
            if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
                PROPVARIANT varName;
                PropVariantInit(&varName);
                if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) &&
                    varName.vt == VT_LPWSTR && varName.pwszVal) {
                    friendly = wideToUtf8(varName.pwszVal);
                }
                PropVariantClear(&varName);
                props->Release();
            }

            std::wstring devIdW;
            LPWSTR rawId = nullptr;
            if (SUCCEEDED(dev->GetId(&rawId)) && rawId) {
                devIdW = rawId;
                CoTaskMemFree(rawId);
            }

            const bool isHercules = containsIgnoreCase(friendly, "hercules") ||
                                    containsIgnoreCase(friendly, "stream 200") ||
                                    containsIgnoreCase(friendly, "stream200");
            if (!isHercules) {
                // Keep non-Hercules render endpoints solely to discover unassigned Windows app sessions
                if (flow == eRender) {
                    void* pMgr = nullptr;
                    if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &pMgr)) && pMgr) {
                        EndpointHandle ep;
                        ep.isHercules = false;
                        ep.isCapture = false;
                        ep.friendlyName = friendly;
                        ep.deviceId = std::move(devIdW);
                        ep.device = dev;
                        ep.sessionMgr = static_cast<IAudioSessionManager2*>(pMgr);
                        extraRenderEndpoints.push_back(std::move(ep));
                        continue;
                    }
                }
                dev->Release();
                continue;
            }

            EndpointHandle ep;
            ep.isHercules = true;
            ep.isCapture = (flow == eCapture);
            ep.friendlyName = friendly;
            ep.deviceId = std::move(devIdW);
            ep.canonicalId = WasapiAudioEngine::canonicalizeEndpointName(friendly, ep.isCapture);
            ep.device = dev;

            void* pMeter = nullptr;
            if (SUCCEEDED(dev->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, &pMeter))) {
                ep.meter = static_cast<IAudioMeterInformation*>(pMeter);
            }
            void* pVol = nullptr;
            if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &pVol))) {
                ep.volume = static_cast<IAudioEndpointVolume*>(pVol);
            }
            if (!ep.isCapture) {
                void* pMgr = nullptr;
                if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &pMgr))) {
                    ep.sessionMgr = static_cast<IAudioSessionManager2*>(pMgr);
                }
            }
            endpoints.push_back(std::move(ep));
        }
        col->Release();
    }

    ~Impl() {
        clearEndpoints();
        if (policyFactory) { policyFactory->Release(); policyFactory = nullptr; }
        if (enumerator) { enumerator->Release(); enumerator = nullptr; }
        if (comOwned) CoUninitialize();
    }
#endif
};

WasapiAudioEngine::WasapiAudioEngine() : impl_(std::make_unique<Impl>()) {}
WasapiAudioEngine::~WasapiAudioEngine() = default;

bool WasapiAudioEngine::initialize(std::string* errorOut) {
#ifdef _WIN32
    std::lock_guard lk(impl_->mtx);
    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hrInit)) {
        impl_->comOwned = true;
    } else if (hrInit != RPC_E_CHANGED_MODE) {
        if (errorOut) *errorOut = "CoInitializeEx failed";
        return false;
    }

    if (!impl_->enumerator) {
        const HRESULT hrEnum = CoCreateInstance(
            __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&impl_->enumerator));
        if (FAILED(hrEnum) || !impl_->enumerator) {
            if (errorOut) *errorOut = "IMMDeviceEnumerator creation failed";
            return false;
        }
    }

    impl_->clearEndpoints();
    impl_->scanFlow(eRender);
    impl_->scanFlow(eCapture);
    impl_->startMicMonitor();
    if (!impl_->policyFactory) {
        impl_->policyFactory = acquireAudioPolicyFactory();
    }
    return true;
#else
    if (errorOut) *errorOut = "WASAPI is Windows-only";
    return false;
#endif
}

void WasapiAudioEngine::refreshEndpoints() {
#ifdef _WIN32
    std::lock_guard lk(impl_->mtx);
    impl_->clearEndpoints();
    impl_->scanFlow(eRender);
    impl_->scanFlow(eCapture);
    impl_->startMicMonitor();
#endif
}

std::array<float, 6> WasapiAudioEngine::pollMicSpectrum() const {
    std::array<float, 6> out{};
#ifdef _WIN32
    for (size_t i = 0; i < 6; ++i) {
        out[i] = impl_->micBands[i].load(std::memory_order_relaxed);
    }
#endif
    return out;
}

std::vector<AudioSourceMeter> WasapiAudioEngine::pollHardwareMeters() {
    std::vector<AudioSourceMeter> out;
#ifdef _WIN32
    std::lock_guard lk(impl_->mtx);
    out.reserve(impl_->endpoints.size());
    for (const auto& ep : impl_->endpoints) {
        AudioSourceMeter m;
        m.id = ep.canonicalId;
        m.displayName = ep.friendlyName;
        m.isCapture = ep.isCapture;
        m.isApp = false;
        if (ep.meter) {
            float p = 0.0f;
            if (SUCCEEDED(ep.meter->GetPeakValue(&p))) m.peak = std::clamp(p, 0.0f, 1.0f);
        }
        if (ep.isCapture && equalsIgnoreCase(ep.canonicalId, "Microphone")) {
            m.peak = std::max(m.peak, impl_->micPeak.load(std::memory_order_relaxed));
        }
        if (ep.volume) {
            float v = 1.0f;
            BOOL muted = FALSE;
            if (SUCCEEDED(ep.volume->GetMasterVolumeLevelScalar(&v))) m.volume = std::clamp(v, 0.0f, 1.0f);
            if (SUCCEEDED(ep.volume->GetMute(&muted))) m.muted = (muted != FALSE);
        }
        out.push_back(std::move(m));
    }
#endif
    return out;
}

std::vector<AudioSourceMeter> WasapiAudioEngine::pollAppSessions() {
    std::vector<AudioSourceMeter> out;
#ifdef _WIN32
    std::lock_guard lk(impl_->mtx);
    if (!impl_->policyFactory) {
        impl_->policyFactory = acquireAudioPolicyFactory();
    }

    // Query exact Windows persisted per-app routing via IAudioPolicyConfigFactory
    auto queryPersistedChannel = [&](DWORD pid) -> std::string {
        if (!impl_->policyFactory || pid == 0) return {};
        HSTRING hDev = nullptr;
        HRESULT hr = impl_->policyFactory->GetPersistedDefaultAudioEndpoint(pid, eRender, eConsole, &hDev);
        if (FAILED(hr) || !hDev || WindowsIsStringEmpty(hDev)) {
            if (hDev) { WindowsDeleteString(hDev); hDev = nullptr; }
            hr = impl_->policyFactory->GetPersistedDefaultAudioEndpoint(pid, eRender, eMultimedia, &hDev);
        }
        if (FAILED(hr) || !hDev || WindowsIsStringEmpty(hDev)) {
            if (hDev) WindowsDeleteString(hDev);
            return {}; // No persisted override in Windows -> Unassigned!
        }
        UINT32 len = 0;
        const wchar_t* raw = WindowsGetStringRawBuffer(hDev, &len);
        const std::string devUtf8 = (raw && len > 0) ? wideToUtf8(std::wstring(raw, len)) : std::string{};
        WindowsDeleteString(hDev);
        if (devUtf8.empty()) return {};

        for (const auto& ep : impl_->endpoints) {
            if (!ep.isCapture && ep.isHercules && isVirtualChannelName(ep.canonicalId) && !ep.deviceId.empty()) {
                const std::string epIdUtf8 = wideToUtf8(ep.deviceId);
                if (!epIdUtf8.empty() && containsIgnoreCase(devUtf8, epIdUtf8)) {
                    return ep.canonicalId;
                }
            }
        }
        return {};
    };

    auto collectFrom = [&](const std::vector<Impl::EndpointHandle>& list) {
        for (const auto& ep : list) {
            if (!ep.sessionMgr) continue;
            IAudioSessionEnumerator* sEnum = nullptr;
            if (FAILED(ep.sessionMgr->GetSessionEnumerator(&sEnum)) || !sEnum) continue;

            int count = 0;
            sEnum->GetCount(&count);
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (FAILED(sEnum->GetSession(i, &ctrl)) || !ctrl) continue;

                AudioSessionState sessState = AudioSessionStateInactive;
                (void)ctrl->GetState(&sessState);
                if (sessState == AudioSessionStateExpired) {
                    ctrl->Release();
                    continue;
                }

                IAudioSessionControl2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    if (ctrl2->IsSystemSoundsSession() != S_OK) {
                        DWORD pid = 0;
                        ctrl2->GetProcessId(&pid);
                        if (pid != 0) {
                            const auto proc = processIdentityFromPid(pid);
                            const std::string persistedCh = queryPersistedChannel(pid);

                            float vol = 1.0f;
                            BOOL muted = FALSE;
                            ISimpleAudioVolume* simpleVol = nullptr;
                            if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&simpleVol))) && simpleVol) {
                                simpleVol->GetMasterVolume(&vol);
                                simpleVol->GetMute(&muted);
                                simpleVol->Release();
                            }

                            float peak = 0.0f;
                            IAudioMeterInformation* meter = nullptr;
                            if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioMeterInformation), reinterpret_cast<void**>(&meter))) && meter) {
                                meter->GetPeakValue(&peak);
                                meter->Release();
                            }

                            // Merge duplicate sessions of same process (e.g. Opera/Chrome/Discord multi-process)
                            auto it = std::find_if(out.begin(), out.end(), [&](const AudioSourceMeter& x) {
                                return equalsIgnoreCase(x.id, proc.exeName);
                            });
                            if (it != out.end()) {
                                it->peak = std::max(it->peak, std::clamp(peak, 0.0f, 1.0f));
                                if (it->routedChannel.empty() && !persistedCh.empty()) {
                                    it->routedChannel = persistedCh;
                                }
                                if (sessState == AudioSessionStateActive) {
                                    it->processId = pid;
                                    if (!persistedCh.empty()) it->routedChannel = persistedCh;
                                }
                            } else {
                                AudioSourceMeter m;
                                m.id = proc.exeName;
                                m.displayName = proc.displayName;
                                m.isCapture = false;
                                m.isApp = true;
                                m.peak = std::clamp(peak, 0.0f, 1.0f);
                                m.volume = std::clamp(vol, 0.0f, 1.0f);
                                m.muted = (muted != FALSE);
                                m.processId = pid;
                                m.routedChannel = persistedCh;
                                if (!proc.fullPath.empty()) {
                                    auto itIco = impl_->iconCache.find(proc.fullPath);
                                    if (itIco == impl_->iconCache.end()) {
                                        itIco = impl_->iconCache.emplace(proc.fullPath, extractExeIconDataUrl(proc.fullPath)).first;
                                    }
                                    m.iconDataUrl = itIco->second;
                                }
                                out.push_back(std::move(m));
                            }
                        }
                    }
                    ctrl2->Release();
                }
                ctrl->Release();
            }
            sEnum->Release();
        }
    };

    collectFrom(impl_->endpoints);
    collectFrom(impl_->extraRenderEndpoints);
#endif
    return out;
}

bool WasapiAudioEngine::setAppRouting(uint32_t processId, std::string_view exeName, std::string_view targetChannel) {
#ifdef _WIN32
    std::lock_guard lk(impl_->mtx);
    if (!impl_->policyFactory) {
        impl_->policyFactory = acquireAudioPolicyFactory();
    }
    if (!impl_->policyFactory) return false;

    // Resolve Stream 200 XLR endpoint device interface ID (or empty to reset to Windows default)
    HSTRING hDeviceId = nullptr;
    if (!targetChannel.empty()) {
        std::wstring rawDevId;
        for (const auto& ep : impl_->endpoints) {
            if (!ep.isCapture && equalsIgnoreCase(ep.canonicalId, targetChannel)) {
                rawDevId = ep.deviceId;
                break;
            }
        }
        if (rawDevId.empty()) return false;
        const std::wstring interfaceId = L"\\\\?\\SWD#MMDEVAPI#" + rawDevId + L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
        if (FAILED(WindowsCreateString(interfaceId.c_str(), static_cast<UINT32>(interfaceId.size()), &hDeviceId))) {
            return false;
        }
    }

    // Collect all active session PIDs belonging to this app (important for multi-process browsers/apps)
    std::set<DWORD> pids;
    if (processId != 0) pids.insert(processId);
    auto collectPids = [&](const std::vector<Impl::EndpointHandle>& list) {
        for (const auto& ep : list) {
            if (!ep.sessionMgr) continue;
            IAudioSessionEnumerator* sEnum = nullptr;
            if (FAILED(ep.sessionMgr->GetSessionEnumerator(&sEnum)) || !sEnum) continue;
            int count = 0;
            sEnum->GetCount(&count);
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (FAILED(sEnum->GetSession(i, &ctrl)) || !ctrl) continue;
                IAudioSessionControl2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    DWORD pid = 0;
                    ctrl2->GetProcessId(&pid);
                    if (pid != 0) {
                        const auto proc = processIdentityFromPid(pid);
                        if (equalsIgnoreCase(proc.exeName, exeName) || equalsIgnoreCase(proc.displayName, exeName)) {
                            pids.insert(pid);
                        }
                    }
                    ctrl2->Release();
                }
                ctrl->Release();
            }
            sEnum->Release();
        }
    };
    if (!exeName.empty()) {
        collectPids(impl_->endpoints);
        collectPids(impl_->extraRenderEndpoints);
    }

    bool anyOk = false;
    for (DWORD pid : pids) {
        const HRESULT hr1 = impl_->policyFactory->SetPersistedDefaultAudioEndpoint(pid, eRender, eConsole, hDeviceId);
        const HRESULT hr2 = impl_->policyFactory->SetPersistedDefaultAudioEndpoint(pid, eRender, eMultimedia, hDeviceId);
        if (SUCCEEDED(hr1) || SUCCEEDED(hr2)) anyOk = true;
    }

    if (hDeviceId) WindowsDeleteString(hDeviceId);
    return anyOk;
#else
    (void)processId; (void)exeName; (void)targetChannel;
    return false;
#endif
}

bool WasapiAudioEngine::resetAllAppRoutingAndVolumes() {
#ifdef _WIN32
    std::lock_guard lk(impl_->mtx);
    bool ok = false;

    // 1. Clear ALL Windows per-app persisted audio output routing (same as Windows Sound Settings "Reset")
    if (!impl_->policyFactory) {
        impl_->policyFactory = acquireAudioPolicyFactory();
    }
    if (impl_->policyFactory) {
        if (SUCCEEDED(impl_->policyFactory->ClearAllPersistedApplicationDefaultEndpoints())) {
            ok = true;
        }
    }

    // 2. Reset all active Windows application session volumes to 100% and unmuted
    auto resetSessionsOn = [&](const std::vector<Impl::EndpointHandle>& list) {
        for (const auto& ep : list) {
            if (!ep.sessionMgr) continue;
            IAudioSessionEnumerator* sEnum = nullptr;
            if (FAILED(ep.sessionMgr->GetSessionEnumerator(&sEnum)) || !sEnum) continue;
            int count = 0;
            sEnum->GetCount(&count);
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (FAILED(sEnum->GetSession(i, &ctrl)) || !ctrl) continue;
                IAudioSessionControl2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    if (ctrl2->IsSystemSoundsSession() != S_OK) {
                        ISimpleAudioVolume* simpleVol = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&simpleVol))) && simpleVol) {
                            (void)simpleVol->SetMasterVolume(1.0f, nullptr);
                            (void)simpleVol->SetMute(FALSE, nullptr);
                            simpleVol->Release();
                            ok = true;
                        }
                    }
                    ctrl2->Release();
                }
                ctrl->Release();
            }
            sEnum->Release();
        }
    };
    resetSessionsOn(impl_->endpoints);
    resetSessionsOn(impl_->extraRenderEndpoints);
    return ok;
#else
    return false;
#endif
}

bool WasapiAudioEngine::setSourceVolume(std::string_view sourceName, float volume0to1) {
#ifdef _WIN32
    const float clamped = std::clamp(volume0to1, 0.0f, 1.0f);
    std::lock_guard lk(impl_->mtx);

    // 1. Hardware endpoint match
    for (const auto& ep : impl_->endpoints) {
        if (equalsIgnoreCase(ep.canonicalId, sourceName) && ep.volume) {
            return SUCCEEDED(ep.volume->SetMasterVolumeLevelScalar(clamped, nullptr));
        }
    }

    // 2. Application session match across all render endpoints (by exeName OR clean displayName)
    bool updatedAny = false;
    auto applyVolOn = [&](const std::vector<Impl::EndpointHandle>& list) {
        for (const auto& ep : list) {
            if (!ep.sessionMgr) continue;
            IAudioSessionEnumerator* sEnum = nullptr;
            if (FAILED(ep.sessionMgr->GetSessionEnumerator(&sEnum)) || !sEnum) continue;
            int count = 0;
            sEnum->GetCount(&count);
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (FAILED(sEnum->GetSession(i, &ctrl)) || !ctrl) continue;
                IAudioSessionControl2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    DWORD pid = 0;
                    ctrl2->GetProcessId(&pid);
                    const auto proc = processIdentityFromPid(pid);
                    if (equalsIgnoreCase(proc.exeName, sourceName) || equalsIgnoreCase(proc.displayName, sourceName)) {
                        ISimpleAudioVolume* simpleVol = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&simpleVol))) && simpleVol) {
                            if (SUCCEEDED(simpleVol->SetMasterVolume(clamped, nullptr))) updatedAny = true;
                            simpleVol->Release();
                        }
                    }
                    ctrl2->Release();
                }
                ctrl->Release();
            }
            sEnum->Release();
        }
    };
    applyVolOn(impl_->endpoints);
    applyVolOn(impl_->extraRenderEndpoints);
    return updatedAny;
#else
    (void)sourceName;
    (void)volume0to1;
    return false;
#endif
}

bool WasapiAudioEngine::setSourceMute(std::string_view sourceName, bool muted) {
#ifdef _WIN32
    std::lock_guard lk(impl_->mtx);

    for (const auto& ep : impl_->endpoints) {
        if (equalsIgnoreCase(ep.canonicalId, sourceName) && ep.volume) {
            return SUCCEEDED(ep.volume->SetMute(muted ? TRUE : FALSE, nullptr));
        }
    }

    bool updatedAny = false;
    auto applyMuteOn = [&](const std::vector<Impl::EndpointHandle>& list) {
        for (const auto& ep : list) {
            if (!ep.sessionMgr) continue;
            IAudioSessionEnumerator* sEnum = nullptr;
            if (FAILED(ep.sessionMgr->GetSessionEnumerator(&sEnum)) || !sEnum) continue;
            int count = 0;
            sEnum->GetCount(&count);
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* ctrl = nullptr;
                if (FAILED(sEnum->GetSession(i, &ctrl)) || !ctrl) continue;
                IAudioSessionControl2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    DWORD pid = 0;
                    ctrl2->GetProcessId(&pid);
                    const auto proc = processIdentityFromPid(pid);
                    if (equalsIgnoreCase(proc.exeName, sourceName) || equalsIgnoreCase(proc.displayName, sourceName)) {
                        ISimpleAudioVolume* simpleVol = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&simpleVol))) && simpleVol) {
                            if (SUCCEEDED(simpleVol->SetMute(muted ? TRUE : FALSE, nullptr))) updatedAny = true;
                            simpleVol->Release();
                        }
                    }
                    ctrl2->Release();
                }
                ctrl->Release();
            }
            sEnum->Release();
        }
    };
    applyMuteOn(impl_->endpoints);
    applyMuteOn(impl_->extraRenderEndpoints);
    return updatedAny;
#else
    (void)sourceName;
    (void)muted;
    return false;
#endif
}

bool WasapiAudioEngine::toggleSourceMute(std::string_view sourceName, bool* newMuteState) {
    auto hw = pollHardwareMeters();
    for (const auto& m : hw) {
        if (equalsIgnoreCase(m.id, sourceName)) {
            const bool next = !m.muted;
            if (setSourceMute(sourceName, next)) {
                if (newMuteState) *newMuteState = next;
                return true;
            }
        }
    }
    auto apps = pollAppSessions();
    for (const auto& m : apps) {
        if (equalsIgnoreCase(m.id, sourceName)) {
            const bool next = !m.muted;
            if (setSourceMute(sourceName, next)) {
                if (newMuteState) *newMuteState = next;
                return true;
            }
        }
    }
    return false;
}

} // namespace osc
