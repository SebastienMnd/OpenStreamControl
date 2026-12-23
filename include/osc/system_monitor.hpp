#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace osc {

struct SystemTelemetry {
    float cpuPercent      = 0.0f;  // 0..100
    float ramPercent      = 0.0f;  // 0..100
    float ramUsedGb       = 0.0f;
    float ramTotalGb      = 0.0f;
    float gpuPercent      = 0.0f;  // 0..100
    float gpuTempC        = 0.0f;  // Celsius (0 if unavailable)
    bool  gpuAvailable    = false;
    float netDownKBps     = 0.0f;  // KB/s
    float netUpKBps       = 0.0f;  // KB/s
    std::string timeStr;           // "HH:MM"
    std::string timeSecStr;        // "HH:MM:SS"
    std::string dateStr;           // "Jeu 17 Dec"
};

struct WindowsAudioDevice {
    std::string id;
    std::string name;
    bool isDefault = false;
};

/// Native Windows system telemetry (CPU, RAM, GPU via NVML/fallback, Network via GetIfTable2)
/// and native OS actions (SendInput hotkeys, ShellExecute launcher, scroll/zoom/timeline, default audio switcher).
class SystemMonitor {
public:
    SystemMonitor();
    ~SystemMonitor();

    SystemMonitor(const SystemMonitor&) = delete;
    SystemMonitor& operator=(const SystemMonitor&) = delete;

    /// Polls CPU, RAM, GPU, Network throughput and local clock/date. Safe to call ~1-2 times/sec.
    SystemTelemetry pollTelemetry();

    /// Lists active Windows playback audio devices.
    static std::vector<WindowsAudioDevice> listPlaybackDevices();

    /// Switches Windows default playback device (Console + Multimedia + Communications).
    /// If targetDeviceId is empty or "cycle", cycles to the next active playback device (or between deviceA & deviceB).
    static bool switchPlaybackDevice(std::string_view targetDeviceId,
                                     std::string_view altDeviceId = {});

    /// Sends a keyboard shortcut string like "Ctrl+Shift+M", "Alt+F4", "Win+D", "F13", "Ctrl+Alt+Delete".
    static bool sendHotkey(std::string_view combo);

    /// Launches an executable (.exe), batch script (.bat/.cmd), PowerShell script (.ps1), or URL/file.
    static bool launchApp(std::string_view path, std::string_view args = {});

    /// Opens native Windows file picker for .exe, .bat, .cmd, .ps1, .url, .lnk and returns UTF-8 path (empty if cancelled).
    static std::string browseExecutableFile();

    /// Enables or disables Windows user startup (HKCU\Software\Microsoft\Windows\CurrentVersion\Run).
    static bool setWindowsAutostart(bool enabled, bool startMinimized);

    /// Returns true if OpenStreamControl is currently registered in Windows user startup.
    static bool isWindowsAutostartEnabled();

    /// Sends encoder scroll / hscroll / zoom / timeline input for a given delta (+1 / -1).
    static bool sendEncoderInput(std::string_view mode, int delta);

    /// Sends encoder click action ("reset_zoom", "middle_click", "play_pause", "none").
    static bool sendEncoderClick(std::string_view clickAction);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace osc
