#pragma once

#include "hsm/device_service.hpp"
#include "hsm/mic_dsp.hpp"
#include "osc/app_paths.hpp"
#include "osc/config.hpp"
#include "osc/lcd_theme.hpp"
#include "osc/media_control.hpp"
#include "osc/tile_compositor.hpp"
#include "osc/wasapi_audio.hpp"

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
    std::string lcdTheme;
    std::string lineOutSource;
    std::vector<AudioSourceMeter> hardwareMeters;
    std::vector<AudioSourceMeter> appSessions;
    MediaNowPlaying media;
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

    void setStateCallback(StateCallback cb);
    void setDebugLogging(bool enabled) noexcept { debugLog_.store(enabled); }

    // Thread-safe software -> hardware controls (ready for Phase 3 WebView2 JSON-RPC)
    AppConfig configCopy() const;
    bool updateConfig(const AppConfig& newConfig, bool persistToDisk = true);
    void setActivePage(int pageIndex);
    void nextPage();
    void prevPage();
    void setLcdTheme(std::string_view themeId);
    void cycleLcdTheme();
    void setLcdBrightness(int percent20to100);
    void setLineOutSource(std::string_view sourceId); // "audience" | "creator" | "microphone" | "line_in"
    void applyMicDspProfile(const hsm::MicDspProfile& profile);

    [[nodiscard]] EngineLiveSnapshot snapshot() const;

    /// Maps logical line-out source name to the exact one-hot bit in Hsm02MixerSwitch::RoutingMask (0x78).
    static uint32_t lineOutSourceToSwitchBit(std::string_view sourceId) noexcept;

private:
    void handleHardwareEvent(const hsm::InputEvent& ev, const hsm::Hsm02InputState& st);
    void executeButtonAction(const ButtonActionConfig& action);
    void syncHardwareOnConnect();
    void updateHardwareLedsLocked(const hsm::Hsm02InputState& st);
    void renderLoop(std::stop_token stoken);

    AppPaths paths_;
    mutable std::mutex mtx_;
    AppConfig config_;

    hsm::Hsm02DeviceService device_;
    WasapiAudioEngine audio_;
    TileCompositor compositor_;

    std::atomic<bool> running_{false};
    std::atomic<bool> debugLog_{false};
    std::jthread renderThread_;
    StateCallback stateCb_;

    // Live runtime state (guarded by mtx_)
    bool hwConnected_       = false;
    bool initialHwSynced_   = false;
    bool isCreatorMode_     = true;
    bool isVolumeMuted_     = false;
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
    EngineLiveSnapshot lastSnapshot_;
};

} // namespace osc
