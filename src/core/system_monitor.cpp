#include "osc/system_monitor.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <mmreg.h>
#include <commdlg.h>
#include <shellapi.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#endif

namespace osc {

namespace {

#ifdef _WIN32
std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string toLowerCopy(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string trimCopy(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

// Dynamic NVML types (zero compile-time dependency on CUDA/NVML SDK!)
using NvmlDevice = void*;
struct NvmlUtilization { unsigned int gpu; unsigned int memory; };
using FnNvmlInit         = int (*)(void);
using FnNvmlShutdown     = int (*)(void);
using FnNvmlGetHandleIdx = int (*)(unsigned int, NvmlDevice*);
using FnNvmlGetUtil      = int (*)(NvmlDevice, NvmlUtilization*);
using FnNvmlGetTemp      = int (*)(NvmlDevice, unsigned int, unsigned int*);

// Undocumented Windows IPolicyConfig COM interface for switching default playback device
struct IPolicyConfigOsc : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, int64_t*, int64_t*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, int64_t*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole role) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

constexpr CLSID kClsidPolicyConfigClient = {0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};
constexpr IID   kIidPolicyConfig         = {0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}};

WORD tokenToVk(const std::string& tok) {
    if (tok == "ctrl" || tok == "control") return VK_CONTROL;
    if (tok == "shift" || tok == "maj") return VK_SHIFT;
    if (tok == "alt") return VK_MENU;
    if (tok == "win" || tok == "meta" || tok == "super") return VK_LWIN;
    if (tok == "enter" || tok == "return" || tok == "entree") return VK_RETURN;
    if (tok == "esc" || tok == "escape" || tok == "echap") return VK_ESCAPE;
    if (tok == "space" || tok == "espace") return VK_SPACE;
    if (tok == "tab") return VK_TAB;
    if (tok == "backspace" || tok == "back") return VK_BACK;
    if (tok == "delete" || tok == "del" || tok == "suppr") return VK_DELETE;
    if (tok == "insert" || tok == "ins") return VK_INSERT;
    if (tok == "home") return VK_HOME;
    if (tok == "end" || tok == "fin") return VK_END;
    if (tok == "pageup" || tok == "pgup") return VK_PRIOR;
    if (tok == "pagedown" || tok == "pgdn") return VK_NEXT;
    if (tok == "up" || tok == "arrowup") return VK_UP;
    if (tok == "down" || tok == "arrowdown") return VK_DOWN;
    if (tok == "left" || tok == "arrowleft") return VK_LEFT;
    if (tok == "right" || tok == "arrowright") return VK_RIGHT;
    if (tok == "printscreen" || tok == "prtsc") return VK_SNAPSHOT;
    if (tok == "pause") return VK_PAUSE;
    if (tok == "playpause") return VK_MEDIA_PLAY_PAUSE;
    if (tok == "nexttrack") return VK_MEDIA_NEXT_TRACK;
    if (tok == "prevtrack") return VK_MEDIA_PREV_TRACK;
    if (tok == "volup") return VK_VOLUME_UP;
    if (tok == "voldown") return VK_VOLUME_DOWN;
    if (tok == "volmute") return VK_VOLUME_MUTE;
    if (tok == "+" || tok == "plus") return VK_OEM_PLUS;
    if (tok == "-" || tok == "minus") return VK_OEM_MINUS;

    if (tok.size() >= 2 && tok[0] == 'f') {
        int fn = std::atoi(tok.c_str() + 1);
        if (fn >= 1 && fn <= 24) return static_cast<WORD>(VK_F1 + (fn - 1));
    }
    if (tok.size() == 1) {
        const char c = tok[0];
        if (c >= 'a' && c <= 'z') return static_cast<WORD>('A' + (c - 'a'));
        if (c >= '0' && c <= '9') return static_cast<WORD>(c);
        SHORT vk = VkKeyScanA(c);
        if (vk != -1) return static_cast<WORD>(vk & 0xFF);
    }
    return 0;
}

uint64_t fileTimeToU64(const FILETIME& ft) noexcept {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
}
#endif

} // namespace

struct SystemMonitor::Impl {
#ifdef _WIN32
    uint64_t prevIdle   = 0;
    uint64_t prevKernel = 0;
    uint64_t prevUser   = 0;
    bool     hasCpuPrev = false;

    uint64_t prevInOctets  = 0;
    uint64_t prevOutOctets = 0;
    std::chrono::steady_clock::time_point prevNetTime{};
    bool     hasNetPrev = false;

    // Optional NVML dynamic loader for NVIDIA GPU usage + temperature
    HMODULE nvmlDll = nullptr;
    FnNvmlInit nvmlInit = nullptr;
    FnNvmlShutdown nvmlShutdown = nullptr;
    FnNvmlGetHandleIdx nvmlGetHandle = nullptr;
    FnNvmlGetUtil nvmlGetUtil = nullptr;
    FnNvmlGetTemp nvmlGetTemp = nullptr;
    NvmlDevice nvmlDev = nullptr;
    bool nvmlReady = false;

    void initNvml() {
        nvmlDll = LoadLibraryW(L"nvml.dll");
        if (!nvmlDll) {
            nvmlDll = LoadLibraryW(L"C:\\Windows\\System32\\nvml.dll");
        }
        if (!nvmlDll) return;
        nvmlInit      = reinterpret_cast<FnNvmlInit>(GetProcAddress(nvmlDll, "nvmlInit_v2"));
        nvmlShutdown  = reinterpret_cast<FnNvmlShutdown>(GetProcAddress(nvmlDll, "nvmlShutdown"));
        nvmlGetHandle = reinterpret_cast<FnNvmlGetHandleIdx>(GetProcAddress(nvmlDll, "nvmlDeviceGetHandleByIndex_v2"));
        nvmlGetUtil   = reinterpret_cast<FnNvmlGetUtil>(GetProcAddress(nvmlDll, "nvmlDeviceGetUtilizationRates"));
        nvmlGetTemp   = reinterpret_cast<FnNvmlGetTemp>(GetProcAddress(nvmlDll, "nvmlDeviceGetTemperature"));
        if (nvmlInit && nvmlGetHandle && nvmlGetUtil && nvmlGetTemp) {
            if (nvmlInit() == 0 && nvmlGetHandle(0, &nvmlDev) == 0 && nvmlDev) {
                nvmlReady = true;
            }
        }
    }

    ~Impl() {
        if (nvmlReady && nvmlShutdown) nvmlShutdown();
        if (nvmlDll) FreeLibrary(nvmlDll);
    }
#endif
};

SystemMonitor::SystemMonitor() : impl_(std::make_unique<Impl>()) {
#ifdef _WIN32
    impl_->initNvml();
#endif
}

SystemMonitor::~SystemMonitor() = default;

SystemTelemetry SystemMonitor::pollTelemetry() {
    SystemTelemetry out;
#ifdef _WIN32
    // 1. CPU %
    FILETIME ftIdle{}, ftKernel{}, ftUser{};
    if (GetSystemTimes(&ftIdle, &ftKernel, &ftUser)) {
        const uint64_t idle   = fileTimeToU64(ftIdle);
        const uint64_t kernel = fileTimeToU64(ftKernel);
        const uint64_t user   = fileTimeToU64(ftUser);
        if (impl_->hasCpuPrev) {
            const uint64_t dIdle   = idle - impl_->prevIdle;
            const uint64_t dKernel = kernel - impl_->prevKernel;
            const uint64_t dUser   = user - impl_->prevUser;
            const uint64_t total   = dKernel + dUser;
            if (total > 0) {
                const double busy = static_cast<double>(total > dIdle ? (total - dIdle) : 0);
                out.cpuPercent = std::clamp(static_cast<float>((busy * 100.0) / static_cast<double>(total)), 0.0f, 100.0f);
            }
        }
        impl_->prevIdle   = idle;
        impl_->prevKernel = kernel;
        impl_->prevUser   = user;
        impl_->hasCpuPrev = true;
    }

    // 2. RAM % & GB
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        out.ramPercent = static_cast<float>(mem.dwMemoryLoad);
        constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
        out.ramTotalGb = static_cast<float>(static_cast<double>(mem.ullTotalPhys) / kGiB);
        out.ramUsedGb  = static_cast<float>(static_cast<double>(mem.ullTotalPhys - mem.ullAvailPhys) / kGiB);
    }

    // 3. GPU (NVIDIA NVML dynamic)
    if (impl_->nvmlReady && impl_->nvmlDev) {
        NvmlUtilization util{};
        unsigned int temp = 0;
        const bool okUtil = (impl_->nvmlGetUtil(impl_->nvmlDev, &util) == 0);
        const bool okTemp = (impl_->nvmlGetTemp(impl_->nvmlDev, 0 /*NVML_TEMPERATURE_GPU*/, &temp) == 0);
        if (okUtil || okTemp) {
            out.gpuAvailable = true;
            if (okUtil) out.gpuPercent = std::clamp(static_cast<float>(util.gpu), 0.0f, 100.0f);
            if (okTemp) out.gpuTempC   = static_cast<float>(temp);
        }
    }

    // 4. Network throughput (KB/s) across active physical Ethernet/Wi-Fi interfaces
    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) == NO_ERROR && table) {
        uint64_t sumIn = 0;
        uint64_t sumOut = 0;
        for (ULONG i = 0; i < table->NumEntries; ++i) {
            const MIB_IF_ROW2& row = table->Table[i];
            if (row.OperStatus != IfOperStatusUp) continue;
            if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.Type == IF_TYPE_TUNNEL) continue;
            if (!row.InterfaceAndOperStatusFlags.HardwareInterface) continue;
            sumIn  += row.InOctets;
            sumOut += row.OutOctets;
        }
        FreeMibTable(table);

        const auto now = std::chrono::steady_clock::now();
        if (impl_->hasNetPrev) {
            const double dt = std::chrono::duration<double>(now - impl_->prevNetTime).count();
            if (dt > 0.05) {
                const uint64_t dIn  = (sumIn >= impl_->prevInOctets) ? (sumIn - impl_->prevInOctets) : 0;
                const uint64_t dOut = (sumOut >= impl_->prevOutOctets) ? (sumOut - impl_->prevOutOctets) : 0;
                out.netDownKBps = static_cast<float>((static_cast<double>(dIn) / 1024.0) / dt);
                out.netUpKBps   = static_cast<float>((static_cast<double>(dOut) / 1024.0) / dt);
            }
        }
        impl_->prevInOctets  = sumIn;
        impl_->prevOutOctets = sumOut;
        impl_->prevNetTime   = now;
        impl_->hasNetPrev    = true;
    }

    // 5. Local Clock & Date (French compact format)
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char tBuf[16]{};
    std::snprintf(tBuf, sizeof(tBuf), "%02u:%02u", st.wHour, st.wMinute);
    out.timeStr = tBuf;
    std::snprintf(tBuf, sizeof(tBuf), "%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
    out.timeSecStr = tBuf;

    static constexpr const char* kDays[7]    = {"Dim", "Lun", "Mar", "Mer", "Jeu", "Ven", "Sam"};
    static constexpr const char* kMonths[12] = {"Jan", "Fev", "Mar", "Avr", "Mai", "Jun", "Jul", "Aou", "Sep", "Oct", "Nov", "Dec"};
    const char* dayStr   = (st.wDayOfWeek < 7) ? kDays[st.wDayOfWeek] : "";
    const char* monthStr = (st.wMonth >= 1 && st.wMonth <= 12) ? kMonths[st.wMonth - 1] : "";
    char dBuf[32]{};
    std::snprintf(dBuf, sizeof(dBuf), "%s %02u %s", dayStr, st.wDay, monthStr);
    out.dateStr = dBuf;
#endif
    return out;
}

std::vector<WindowsAudioDevice> SystemMonitor::listPlaybackDevices() {
    std::vector<WindowsAudioDevice> out;
#ifdef _WIN32
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool coOwned = SUCCEEDED(hrCo);

    IMMDeviceEnumerator* enumerator = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) && enumerator) {
        std::wstring defaultId;
        IMMDevice* defDev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
            LPWSTR rawDef = nullptr;
            if (SUCCEEDED(defDev->GetId(&rawDef)) && rawDef) {
                defaultId = rawDef;
                CoTaskMemFree(rawDef);
            }
            defDev->Release();
        }

        IMMDeviceCollection* col = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) && col) {
            UINT count = 0;
            col->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (FAILED(col->Item(i, &dev)) || !dev) continue;

                LPWSTR rawId = nullptr;
                std::wstring idW;
                if (SUCCEEDED(dev->GetId(&rawId)) && rawId) {
                    idW = rawId;
                    CoTaskMemFree(rawId);
                }

                std::string friendly = "(inconnu)";
                IPropertyStore* props = nullptr;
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

                if (!idW.empty()) {
                    WindowsAudioDevice item;
                    item.id        = wideToUtf8(idW);
                    item.name      = friendly;
                    item.isDefault = (idW == defaultId);
                    out.push_back(std::move(item));
                }
                dev->Release();
            }
            col->Release();
        }
        enumerator->Release();
    }

    if (coOwned) CoUninitialize();
#endif
    return out;
}

bool SystemMonitor::switchPlaybackDevice(std::string_view targetDeviceId, std::string_view altDeviceId) {
#ifdef _WIN32
    const auto devs = listPlaybackDevices();
    if (devs.empty()) return false;

    std::string chosenId;
    if (targetDeviceId.empty() || targetDeviceId == "cycle") {
        // Cycle to the next active playback device
        size_t curIdx = 0;
        for (size_t i = 0; i < devs.size(); ++i) {
            if (devs[i].isDefault) { curIdx = i; break; }
        }
        chosenId = devs[(curIdx + 1) % devs.size()].id;
    } else if (!altDeviceId.empty() && altDeviceId != targetDeviceId) {
        // Toggle between targetDeviceId and altDeviceId
        bool targetIsDefault = false;
        for (const auto& d : devs) {
            if (d.id == targetDeviceId && d.isDefault) { targetIsDefault = true; break; }
        }
        chosenId = targetIsDefault ? std::string(altDeviceId) : std::string(targetDeviceId);
    } else {
        chosenId = std::string(targetDeviceId);
    }

    const std::wstring chosenW = utf8ToWide(chosenId);
    if (chosenW.empty()) return false;

    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool coOwned = SUCCEEDED(hrCo);

    bool ok = false;
    IPolicyConfigOsc* policy = nullptr;
    if (SUCCEEDED(CoCreateInstance(kClsidPolicyConfigClient, nullptr, CLSCTX_ALL,
                                   kIidPolicyConfig, reinterpret_cast<void**>(&policy))) && policy) {
        const HRESULT h1 = policy->SetDefaultEndpoint(chosenW.c_str(), eConsole);
        const HRESULT h2 = policy->SetDefaultEndpoint(chosenW.c_str(), eMultimedia);
        const HRESULT h3 = policy->SetDefaultEndpoint(chosenW.c_str(), eCommunications);
        ok = SUCCEEDED(h1) || SUCCEEDED(h2) || SUCCEEDED(h3);
        policy->Release();
    }

    if (coOwned) CoUninitialize();
    return ok;
#else
    (void)targetDeviceId; (void)altDeviceId;
    return false;
#endif
}

bool SystemMonitor::sendHotkey(std::string_view combo) {
#ifdef _WIN32
    if (combo.empty()) return false;
    std::vector<WORD> vks;
    std::stringstream ss{std::string(combo)};
    std::string part;
    while (std::getline(ss, part, '+')) {
        const std::string t = toLowerCopy(trimCopy(part));
        if (t.empty()) continue;
        const WORD vk = tokenToVk(t);
        if (vk != 0) vks.push_back(vk);
    }
    if (vks.empty()) return false;

    std::vector<INPUT> inputs;
    inputs.reserve(vks.size() * 2);
    for (WORD vk : vks) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        inputs.push_back(in);
    }
    for (auto it = vks.rbegin(); it != vks.rend(); ++it) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = *it;
        in.ki.dwFlags = KEYEVENTF_KEYUP;
        inputs.push_back(in);
    }
    return SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)) == inputs.size();
#else
    (void)combo;
    return false;
#endif
}

bool SystemMonitor::launchApp(std::string_view path, std::string_view args) {
#ifdef _WIN32
    const std::string trimmed = trimCopy(path);
    if (trimmed.empty()) return false;

    const std::string lower = toLowerCopy(trimmed);
    const bool isPs1 = lower.size() >= 4 && lower.substr(lower.size() - 4) == ".ps1";

    HINSTANCE res = nullptr;
    if (isPs1) {
        std::wstring psArgs = L"-NoProfile -ExecutionPolicy Bypass -File \"" + utf8ToWide(trimmed) + L"\"";
        if (!args.empty()) psArgs += L" " + utf8ToWide(args);
        res = ShellExecuteW(nullptr, L"open", L"powershell.exe", psArgs.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        const std::wstring wPath = utf8ToWide(trimmed);
        const std::wstring wArgs = utf8ToWide(args);
        res = ShellExecuteW(nullptr, L"open", wPath.c_str(),
                            wArgs.empty() ? nullptr : wArgs.c_str(), nullptr, SW_SHOWNORMAL);
    }
    return reinterpret_cast<intptr_t>(res) > 32;
#else
    (void)path; (void)args;
    return false;
#endif
}

std::string SystemMonitor::browseExecutableFile() {
#ifdef _WIN32
    wchar_t fileBuf[MAX_PATH * 2]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter =
        L"Applications & Scripts (*.exe;*.bat;*.cmd;*.ps1;*.url;*.lnk)\0*.exe;*.bat;*.cmd;*.ps1;*.url;*.lnk\0"
        L"Tous les fichiers (*.*)\0*.*\0\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = L"Sélectionner une application ou un fichier";
    if (GetOpenFileNameW(&ofn)) {
        return wideToUtf8(std::wstring(fileBuf));
    }
#endif
    return {};
}

bool SystemMonitor::setWindowsAutostart(bool enabled, bool startMinimized) {
#ifdef _WIN32
    constexpr wchar_t kRunSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    constexpr wchar_t kValueName[] = L"OpenStreamControl";

    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunSubKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    bool ok = false;
    if (!enabled) {
        const LSTATUS st = RegDeleteValueW(hKey, kValueName);
        ok = (st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND);
    } else {
        wchar_t exePath[MAX_PATH * 2]{};
        const DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
        if (len > 0) {
            std::wstring cmd = L"\"" + std::wstring(exePath, len) + L"\"";
            if (startMinimized) cmd += L" --minimized";
            const DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
            ok = (RegSetValueExW(hKey, kValueName, 0, REG_SZ,
                                 reinterpret_cast<const BYTE*>(cmd.c_str()), bytes) == ERROR_SUCCESS);
        }
    }
    RegCloseKey(hKey);
    return ok;
#else
    (void)enabled; (void)startMinimized;
    return false;
#endif
}

bool SystemMonitor::isWindowsAutostartEnabled() {
#ifdef _WIN32
    constexpr wchar_t kRunSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    constexpr wchar_t kValueName[] = L"OpenStreamControl";
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunSubKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    const LSTATUS st = RegQueryValueExW(hKey, kValueName, nullptr, &type, nullptr, nullptr);
    RegCloseKey(hKey);
    return (st == ERROR_SUCCESS && type == REG_SZ);
#else
    return false;
#endif
}

bool SystemMonitor::sendEncoderInput(std::string_view mode, int delta) {
#ifdef _WIN32
    if (delta == 0) return false;
    const int sign = delta > 0 ? 1 : -1;

    if (mode == "scroll") {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        // Clockwise (+1) scrolls down (-WHEEL_DELTA), counter-clockwise (-1) scrolls up (+WHEEL_DELTA)
        in.mi.mouseData = static_cast<DWORD>(-sign * WHEEL_DELTA);
        return SendInput(1, &in, sizeof(INPUT)) == 1;
    }
    if (mode == "hscroll") {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_HWHEEL;
        in.mi.mouseData = static_cast<DWORD>(sign * WHEEL_DELTA);
        return SendInput(1, &in, sizeof(INPUT)) == 1;
    }
    if (mode == "zoom") {
        INPUT inputs[3]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = VK_CONTROL;
        inputs[1].type = INPUT_MOUSE;
        inputs[1].mi.dwFlags = MOUSEEVENTF_WHEEL;
        inputs[1].mi.mouseData = static_cast<DWORD>(sign * WHEEL_DELTA);
        inputs[2].type = INPUT_KEYBOARD;
        inputs[2].ki.wVk = VK_CONTROL;
        inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
        return SendInput(3, inputs, sizeof(INPUT)) == 3;
    }
    if (mode == "timeline") {
        const WORD vk = sign > 0 ? VK_RIGHT : VK_LEFT;
        INPUT inputs[2]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = vk;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = vk;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        return SendInput(2, inputs, sizeof(INPUT)) == 2;
    }
    return false;
#else
    (void)mode; (void)delta;
    return false;
#endif
}

bool SystemMonitor::sendEncoderClick(std::string_view clickAction) {
#ifdef _WIN32
    if (clickAction == "reset_zoom") {
        return sendHotkey("Ctrl+0");
    }
    if (clickAction == "middle_click") {
        INPUT inputs[2]{};
        inputs[0].type = INPUT_MOUSE;
        inputs[0].mi.dwFlags = MOUSEEVENTF_MIDDLEDOWN;
        inputs[1].type = INPUT_MOUSE;
        inputs[1].mi.dwFlags = MOUSEEVENTF_MIDDLEUP;
        return SendInput(2, inputs, sizeof(INPUT)) == 2;
    }
    if (clickAction == "play_pause") {
        return sendHotkey("PlayPause");
    }
    return false;
#else
    (void)clickAction;
    return false;
#endif
}

} // namespace osc
