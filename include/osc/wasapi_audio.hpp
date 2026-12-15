#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace osc {

struct AudioSourceMeter {
    std::string id;          // Canonical short name ("Microphone", "Chat", "Game", "Music", "System", "Aux", "Line-In", "Optique", or app exe "Discord.exe")
    std::string displayName; // Full Windows endpoint or process name
    bool isCapture = false;  // true = IN (Capture), false = OUT (Render)
    bool isApp     = false;  // true = Windows application session, false = Stream 200 XLR hardware endpoint
    float peak     = 0.0f;   // Real-time peak level 0.0f..1.0f
    float volume   = 1.0f;   // Scalar volume 0.0f..1.0f
    bool muted     = false;
};

/// Native Windows WASAPI Core Audio engine for Stream 200 XLR endpoints and per-application sessions.
class WasapiAudioEngine {
public:
    WasapiAudioEngine();
    ~WasapiAudioEngine();

    WasapiAudioEngine(const WasapiAudioEngine&) = delete;
    WasapiAudioEngine& operator=(const WasapiAudioEngine&) = delete;

    /// Initializes COM/WASAPI and enumerates Stream 200 XLR endpoints.
    bool initialize(std::string* errorOut = nullptr);

    /// Re-scans endpoints (call after USB hot-plug or device changes).
    void refreshEndpoints();

    /// Returns a live snapshot of all Stream 200 XLR hardware endpoints (peaks, volume, mute).
    std::vector<AudioSourceMeter> pollHardwareMeters();

    /// Returns a live snapshot of active Windows application audio sessions (e.g. "opera.exe", "Discord.exe").
    std::vector<AudioSourceMeter> pollAppSessions();

    /// Adjusts volume (0.0f..1.0f) of a Stream 200 XLR endpoint OR a Windows application by canonical name (case-insensitive).
    bool setSourceVolume(std::string_view sourceName, float volume0to1);

    /// Sets mute state of a Stream 200 XLR endpoint OR a Windows application by canonical name (case-insensitive).
    bool setSourceMute(std::string_view sourceName, bool muted);

    /// Toggles mute state and returns the new mute state (or false if source not found).
    bool toggleSourceMute(std::string_view sourceName, bool* newMuteState = nullptr);

    /// Maps a Windows friendly endpoint name (e.g. "Music (Hercules Stream 200 XLR)") to its canonical short name ("Music").
    static std::string canonicalizeEndpointName(std::string_view friendlyName, bool isCapture);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace osc
