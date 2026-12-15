#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct AudioTrack {
    std::string name;
    bool isCapture = false; // false = OUT (Render), true = IN (Capture)
    IMMDevice* device = nullptr;
    IAudioMeterInformation* meter = nullptr;
    IAudioEndpointVolume* volume = nullptr;

    void release() noexcept {
        if (volume) { volume->Release(); volume = nullptr; }
        if (meter)  { meter->Release();  meter  = nullptr; }
        if (device) { device->Release(); device = nullptr; }
    }
};

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    auto it = std::search(
        haystack.begin(), haystack.end(),
        needle.begin(), needle.end(),
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        }
    );
    return it != haystack.end();
}

void enumerateEndpoints(IMMDeviceEnumerator* enumerator,
                        EDataFlow flow,
                        bool showAll,
                        std::vector<AudioTrack>& outTracks) {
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
        std::string friendlyName = "(inconnu)";
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
            PROPVARIANT varName;
            PropVariantInit(&varName);
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) &&
                varName.vt == VT_LPWSTR && varName.pwszVal) {
                friendlyName = wideToUtf8(varName.pwszVal);
            }
            PropVariantClear(&varName);
            props->Release();
        }

        const bool isHercules = containsCaseInsensitive(friendlyName, "hercules") ||
                                containsCaseInsensitive(friendlyName, "stream 200") ||
                                containsCaseInsensitive(friendlyName, "stream200");

        if (!showAll && !isHercules) {
            dev->Release();
            continue;
        }

        AudioTrack tr{};
        tr.name      = friendlyName;
        tr.isCapture = (flow == eCapture);
        tr.device    = dev;

        (void)dev->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr,
                            reinterpret_cast<void**>(&tr.meter));
        (void)dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                            reinterpret_cast<void**>(&tr.volume));

        outTracks.push_back(std::move(tr));
    }

    col->Release();
}

std::string buildBar(float peak01, int width = 28) {
    const float clamped = std::clamp(peak01, 0.0f, 1.0f);
    const int filled = static_cast<int>(std::round(clamped * static_cast<float>(width)));

    std::string bar;
    bar.reserve(static_cast<size_t>(width) * 12);

    for (int i = 0; i < width; ++i) {
        if (i < filled) {
            if (i >= (width * 85) / 100)      bar += "\x1b[91m█"; // Red (>85%)
            else if (i >= (width * 65) / 100) bar += "\x1b[93m█"; // Yellow (65..85%)
            else                              bar += "\x1b[92m█"; // Green
        } else {
            bar += "\x1b[90m░";
        }
    }
    bar += "\x1b[0m";
    return bar;
}

std::string formatDb(float peak01) {
    if (peak01 <= 0.0001f) return "  -inf dB";
    const float db = 20.0f * std::log10(peak01);
    return std::format("{:6.1f} dB", db);
}

std::string trimTrackName(std::string name, size_t maxLen = 36) {
    if (name.size() <= maxLen) {
        name.append(maxLen - name.size(), ' ');
        return name;
    }
    return name.substr(0, maxLen - 1) + "~";
}

void renderTracks(const std::vector<AudioTrack>& tracks, bool clearScreen) {
    std::string frame;
    frame.reserve(4096);
    if (clearScreen) {
        frame += "\x1b[H"; // Move cursor to top-left without flicker
    }

    frame += "\x1b[1;36m================================================================================\x1b[0m\n";
    frame += "\x1b[1;37m  OpenStream Control — Vu-metres temps reel Stream 200 XLR (WASAPI IN & OUT)\x1b[0m\n";
    frame += "\x1b[90m  Ctrl+C pour quitter | Compatible simultanement avec test_mixeur.ps1\x1b[0m\n";
    frame += "\x1b[1;36m================================================================================\x1b[0m\n\n";

    auto renderGroup = [&](bool capture, const char* title) {
        frame += std::format("\x1b[1;33m{}\x1b[0m\n", title);
        int count = 0;
        for (const auto& t : tracks) {
            if (t.isCapture != capture) continue;
            ++count;

            float peak = 0.0f;
            if (t.meter) (void)t.meter->GetPeakValue(&peak);

            BOOL muted = FALSE;
            float volScalar = 1.0f;
            if (t.volume) {
                (void)t.volume->GetMute(&muted);
                (void)t.volume->GetMasterVolumeLevelScalar(&volScalar);
            }

            const std::string muteTag = muted ? "\x1b[91m[MUTE]\x1b[0m" : "\x1b[92m[ ON ]\x1b[0m";
            frame += std::format("  {} {} {:3.0f}% {} {} (Win:{:3.0f}%)\n",
                                 trimTrackName(t.name, 34),
                                 buildBar(peak, 24),
                                 peak * 100.0f,
                                 formatDb(peak),
                                 muteTag,
                                 volScalar * 100.0f);
        }
        if (count == 0) {
            frame += "  (Aucun peripherique actif trouve)\n";
        }
        frame += "\n";
    };

    renderGroup(false, "SORTIES (OUT — PC -> Stream 200 XLR)");
    renderGroup(true,  "ENTREES (IN  — Stream 200 XLR -> PC)");

    std::cout << frame << std::flush;
}

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);

    // Enable ANSI colors & cursor positioning in Windows console
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(hOut, &mode)) {
        SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }

    bool showAll = false;
    bool once = false;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--all")  showAll = true;
        if (arg == "--once") once = true;
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        std::cerr << "[ERREUR] CoInitializeEx a echoue.\n";
        return 1;
    }

    IMMDeviceEnumerator* enumerator = nullptr;
    hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator),
        reinterpret_cast<void**>(&enumerator)
    );
    if (FAILED(hr) || !enumerator) {
        std::cerr << "[ERREUR] Impossible de creer IMMDeviceEnumerator.\n";
        CoUninitialize();
        return 1;
    }

    std::vector<AudioTrack> tracks;
    enumerateEndpoints(enumerator, eRender,  showAll, tracks);
    enumerateEndpoints(enumerator, eCapture, showAll, tracks);

    if (once) {
        renderTracks(tracks, false);
    } else {
        std::cout << "\x1b[2J\x1b[?25l" << std::flush; // Clear screen & hide cursor
        while (true) {
            renderTracks(tracks, true);
            std::this_thread::sleep_for(std::chrono::milliseconds(50)); // 20 FPS
        }
    }

    for (auto& t : tracks) t.release();
    enumerator->Release();
    CoUninitialize();
    return 0;
}
