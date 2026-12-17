#include "osc/media_control.hpp"

#include <algorithm>
#include <filesystem>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#endif

namespace osc {

namespace {

#ifdef _WIN32
void sendVirtualMediaKey(WORD vk) {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = vk;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string processExeFromHwnd(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t buf[MAX_PATH]{};
    DWORD len = MAX_PATH;
    std::string exe;
    if (QueryFullProcessImageNameW(hProc, 0, buf, &len) && len > 0) {
        exe = std::filesystem::path(std::wstring(buf, len)).filename().string();
    }
    CloseHandle(hProc);
    std::transform(exe.begin(), exe.end(), exe.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return exe;
}

struct MediaEnumCtx {
    MediaNowPlaying result;
    int bestPriority = 0;
};

BOOL CALLBACK enumMediaWindows(HWND hwnd, LPARAM lParam) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0 || len > 512) return TRUE;

    std::wstring wtitle(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(hwnd, wtitle.data(), len + 1);
    wtitle.resize(static_cast<size_t>(len));

    const std::string title = wideToUtf8(wtitle);
    const std::string exe = processExeFromHwnd(hwnd);
    auto* ctx = reinterpret_cast<MediaEnumCtx*>(lParam);

    // Priority 3: Spotify playing ("Artist - Track")
    if (exe == "spotify.exe") {
        if (title != "Spotify" && title != "Spotify Free" && title != "Spotify Premium") {
            ctx->bestPriority = 3;
            ctx->result.playing = true;
            ctx->result.processExe = exe;
            if (auto sep = title.find(" - "); sep != std::string::npos) {
                ctx->result.artist = title.substr(0, sep) + " - Spotify";
                ctx->result.title = title.substr(sep + 3);
            } else {
                ctx->result.title = title;
                ctx->result.artist = "Spotify";
            }
            return FALSE; // Best match found
        }
    }

    // Priority 2: VLC Media Player
    if (ctx->bestPriority < 2 && exe == "vlc.exe") {
        if (auto sep = title.rfind(" - VLC"); sep != std::string::npos && sep > 0) {
            ctx->bestPriority = 2;
            ctx->result.playing = true;
            ctx->result.processExe = exe;
            ctx->result.title = title.substr(0, sep);
            ctx->result.artist = "VLC";
        }
    }

    // Priority 1: Browser playing YouTube / Twitch / Music
    if (ctx->bestPriority < 1 &&
        (exe == "opera.exe" || exe == "chrome.exe" || exe == "msedge.exe" || exe == "firefox.exe" || exe == "brave.exe")) {
        if (auto yt = title.find(" - YouTube"); yt != std::string::npos && yt > 0) {
            ctx->bestPriority = 1;
            ctx->result.playing = true;
            ctx->result.processExe = exe;
            ctx->result.title = title.substr(0, yt);
            ctx->result.artist = "YouTube";
        } else if (auto tw = title.find(" - Twitch"); tw != std::string::npos && tw > 0) {
            ctx->bestPriority = 1;
            ctx->result.playing = true;
            ctx->result.processExe = exe;
            ctx->result.title = title.substr(0, tw);
            ctx->result.artist = "Twitch";
        }
    }

    return TRUE;
}
#endif

} // namespace

void MediaController::playPause() {
#ifdef _WIN32
    sendVirtualMediaKey(VK_MEDIA_PLAY_PAUSE);
#endif
}

void MediaController::nextTrack() {
#ifdef _WIN32
    sendVirtualMediaKey(VK_MEDIA_NEXT_TRACK);
#endif
}

void MediaController::prevTrack() {
#ifdef _WIN32
    sendVirtualMediaKey(VK_MEDIA_PREV_TRACK);
#endif
}

MediaNowPlaying MediaController::queryNowPlaying(bool fallbackPlayingState) {
    MediaNowPlaying out;
    out.playing = false;
#ifdef _WIN32
    MediaEnumCtx ctx;
    EnumWindows(enumMediaWindows, reinterpret_cast<LPARAM>(&ctx));
    if (ctx.bestPriority > 0) {
        out = std::move(ctx.result);
        out.playing = fallbackPlayingState;
    }
#else
    (void)fallbackPlayingState;
#endif
    return out;
}

} // namespace osc
