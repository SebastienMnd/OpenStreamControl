#include "osc/wasapi_audio.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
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

#ifdef _WIN32
std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string processNameFromPid(DWORD pid) {
    if (pid == 0) return "System";
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return "PID_" + std::to_string(pid);
    wchar_t buf[MAX_PATH]{};
    DWORD len = MAX_PATH;
    std::string out = "PID_" + std::to_string(pid);
    if (QueryFullProcessImageNameW(hProc, 0, buf, &len) && len > 0) {
        out = std::filesystem::path(std::wstring(buf, len)).filename().string();
    }
    CloseHandle(hProc);
    return out;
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
    std::vector<EndpointHandle> endpoints;

    void clearEndpoints() {
        for (auto& e : endpoints) e.release();
        endpoints.clear();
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

            const bool isHercules = containsIgnoreCase(friendly, "hercules") ||
                                    containsIgnoreCase(friendly, "stream 200") ||
                                    containsIgnoreCase(friendly, "stream200");
            if (!isHercules) {
                dev->Release();
                continue;
            }

            EndpointHandle ep;
            ep.isCapture = (flow == eCapture);
            ep.friendlyName = friendly;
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
#endif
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
    for (const auto& ep : impl_->endpoints) {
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
                    DWORD pid = 0;
                    ctrl2->GetProcessId(&pid);
                    const std::string procName = processNameFromPid(pid);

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

                    // Merge duplicate sessions of same process (e.g. Chrome/Opera multi-process)
                    auto it = std::find_if(out.begin(), out.end(), [&](const AudioSourceMeter& x) {
                        return equalsIgnoreCase(x.id, procName);
                    });
                    if (it != out.end()) {
                        it->peak = std::max(it->peak, std::clamp(peak, 0.0f, 1.0f));
                    } else {
                        out.push_back(AudioSourceMeter{
                            procName, procName, false, true,
                            std::clamp(peak, 0.0f, 1.0f),
                            std::clamp(vol, 0.0f, 1.0f),
                            muted != FALSE
                        });
                    }
                }
                ctrl2->Release();
            }
            ctrl->Release();
        }
        sEnum->Release();
    }
#endif
    return out;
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

    // 2. Application session match across all Stream 200 XLR render endpoints
    bool updatedAny = false;
    for (const auto& ep : impl_->endpoints) {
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
                if (equalsIgnoreCase(processNameFromPid(pid), sourceName)) {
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
    for (const auto& ep : impl_->endpoints) {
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
                if (equalsIgnoreCase(processNameFromPid(pid), sourceName)) {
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
