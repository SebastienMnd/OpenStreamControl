#pragma once

#include "hsm/device_service.hpp"
#include "hsm/mic_dsp.hpp"
#include "osc/app_paths.hpp"
#include "osc/config.hpp"
#include "osc/lcd_theme.hpp"
#include "osc/media_control.hpp"
#include "osc/plugin_manager.hpp"
#include "osc/system_monitor.hpp"
#include "osc/tile_compositor.hpp"
#include "osc/wasapi_audio.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace osc {

/// Snapshot of the live engine state (used by Phase 3 UI for permanent bidirectional sync).
struct EngineLiveSnapshot {
    bool hardwareConnected = false;
    bool isCreatorMode     = true;
    bool isVolumeMuted     = false;
    float masterVolume     = 0.0f;
    int activePage         = 0;
    int lcdBrightness      = 100;
    std::string lcdTheme;
    std::string lineOutSource;
    bool lineOutMuted      = false;
    bool creatorMuted      = false;
    bool audienceMuted     = false;
    std::map<std::string, float> creatorVolumes;
    std::map<std::string, bool>  creatorMutes;
    std::map<std::string, float> audienceVolumes;
    std::map<std::string, bool>  audienceMutes;
    std::vector<AudioSourceMeter> hardwareMeters;
    std::vector<AudioSourceMeter> appSessions;
    std::array<float, 6> micBands{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    SystemTelemetry telemetry;
    bool timerRunning = false;
    uint64_t timerElapsedMs = 0;
    std::string activeMicPresetId;
    std::string activeMicPresetName;
    bool micGateEnabled = true;
    bool micCompEnabled = true;
    bool micLimiterEnabled = true;
    MediaNowPlaying media;
    std::map<std::string, PluginTileState> pluginTiles;
};

/// Central bidirectional real-time engine for OpenStream Control (Stream 200 XLR).
/// Unifies AppPaths/ConfigStore (%APPDATA%), Hsm02DeviceService (WinUSB), WasapiAudioEngine,
/// MediaController, and Blend2D TileCompositor.
class OpenStreamEngine {
public:
    using StateCallback = std::function<void(const EngineLiveSnapshot&)>;

    explicit OpenStreamEngine(std::optional<std::filesystem::path> overrideAppRoot = std::nullopt);
    ~OpenStreamEngine();

    OpenStreamEngine(const OpenStreamEngine&) = delete;
    OpenStreamEngine& operator=(const OpenStreamEngine&) = delete;

    /// Loads %APPDATA%\OpenStreamControl\config.json, initializes WASAPI, and starts the real-time loop.
    bool start(std::string* errorOut = nullptr);
    void stop();

    [[nodiscard]] bool isRunning() const noexcept { return running_.load(); }
    [[nodiscard]] const AppPaths& paths() const noexcept { return paths_; }
    [[nodiscard]] PluginManager& pluginManager() noexcept { return plugins_; }
    [[nodiscard]] const PluginManager& pluginManager() const noexcept { return plugins_; }
    void reloadPlugins();

    void setStateCallback(StateCallback cb);
    void setDebugLogging(bool enabled) noexcept { debugLog_.store(enabled); }

    // Thread-safe software -> hardware controls (ready for Phase 3 WebView2 JSON-RPC)
    AppConfig configCopy() const;
    bool updateConfig(const AppConfig& newConfig, bool persistToDisk = true);
    void setActivePage(int pageIndex);
    void nextPage();
    void prevPage();
    void setLcdTheme(std::string_view themeId);
    void setLcdFont(std::string_view fontId);
    void setVolumeCurveGamma(float gamma, bool persist = true);
    void cycleLcdTheme();
    void setLcdBrightness(int percent0to100);
    void setLineOutSource(std::string_view sourceId); // "audience" | "creator" | "microphone" | "line_in"
    void setLineOutMuted(bool muted);
    void toggleLineOutMute();
    void setOutputMute(std::string_view outputTarget, bool muted); // "audience" | "creator" | "line_out"
    void toggleOutputMute(std::string_view outputTarget);
    bool setAppRouting(uint32_t processId, std::string_view exeName, std::string_view targetChannel);
    bool resetAppRoutingAndVolumes();
    void requestAppRoutingRefresh();
    void setSourceVolume(std::string_view sourceName, float volume0to1, std::string_view busMode = "auto");
    void setSourceMute(std::string_view sourceName, bool muted, std::string_view busMode = "auto");
    void applyMicDspProfile(const hsm::MicDspProfile& profile);
    void applyAndSaveDspSettings(const AudioDspSettings& dsp);
    void saveMicPresets(const std::vector<MicDspPreset>& presets);
    void selectMicPreset(std::string_view presetId);
    void controlTimer(std::string_view action);
    void applyMixPreset(std::string_view snapshotJson);
    void executeMultiAction(std::string_view stepsJson);
    static hsm::MicDspProfile dspSettingsToProfile(const AudioDspSettings& dsp) noexcept;

    [[nodiscard]] EngineLiveSnapshot snapshot() const;

    /// Maps logical line-out source name to the exact one-hot bit in Hsm02MixerSwitch::RoutingMask (0x78).
    static uint32_t lineOutSourceToSwitchBit(std::string_view sourceId) noexcept;

private:
    void handleHardwareEvent(const hsm::InputEvent& ev, const hsm::Hsm02InputState& st);
    void executeButtonAction(const ButtonActionConfig& action, std::string_view gesture = "short");
    void syncPluginsWithConfig();
    void syncHardwareOnConnect();
    void updateHardwareLedsLocked(const hsm::Hsm02InputState& st);
    void renderLoop(std::stop_token stoken);

    AppPaths paths_;
    mutable std::mutex mtx_;
    AppConfig config_;

    hsm::Hsm02DeviceService device_;
    WasapiAudioEngine audio_;
    SystemMonitor sysMon_;
    TileCompositor compositor_;
    PluginManager plugins_;

    std::atomic<bool> running_{false};
    std::atomic<bool> debugLog_{false};
    std::atomic<bool> uiPushRequested_{false};
    std::atomic<bool> appPollRequested_{false};
    std::atomic<bool> mixerDirty_{false};
    std::jthread renderThread_;
    StateCallback stateCb_;

    // Live runtime state (guarded by mtx_)
    bool hwConnected_       = false;
    bool initialHwSynced_   = false;
    bool isCreatorMode_     = true;
    bool isVolumeMuted_     = false;
    bool lineOutMuted_      = false;
    bool creatorMuted_      = false;
    bool audienceMuted_     = false;
    bool timerRunning_      = false;
    uint64_t timerAccumMs_  = 0;
    std::chrono::steady_clock::time_point timerStartTime_{};
    int prevBrightness_     = 100;
    float masterVolume_     = 0.0f;
    bool mediaPlayingHint_  = true;
    uint32_t lastLedSolid_  = 0xFFFFFFFFu;
    uint32_t lastLedBlink_  = 0xFFFFFFFFu;

    std::map<std::string, float> targetVol_;
    std::map<std::string, std::chrono::steady_clock::time_point> lastUserEdit_;
    std::map<std::string, bool> pendingVolWrite_;
    std::map<std::string, bool> targetMuted_;
    std::map<std::string, std::chrono::steady_clock::time_point> lastMuteEdit_;
    std::map<std::string, std::chrono::steady_clock::time_point> lastExternalMuteChange_;
    std::map<std::string, bool> pendingMuteWrite_;
    // Independent hardware DSP bus states (Creator 0..7 vs Audience 8..15)
    std::map<std::string, float> creatorVol_;
    std::map<std::string, bool>  creatorSrcMuted_;
    std::map<std::string, float> audienceVol_;
    std::map<std::string, bool>  audienceSrcMuted_;
    EngineLiveSnapshot lastSnapshot_;
};

} // namespace osc
