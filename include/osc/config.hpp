#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osc {

inline constexpr int kGridCols = 4;
inline constexpr int kGridRows = 3;
inline constexpr int kMaxTilesPerPage = kGridCols * kGridRows; // 12 max
inline constexpr int kEncoderCount = 4;
inline constexpr int kButtonCount = 4;
inline constexpr int kConfigSchemaVersion = 1;

struct TileConfig {
    std::string uid;
    std::string type; // e.g. "disp_vu", "disp_mute", "disp_bus", "disp_48v", "disp_media", plugin widget id
    int col = 0;      // 0..3
    int row = 0;      // 0..2
    int width = 1;    // 1..4
    int height = 1;   // 1..3
    std::map<std::string, std::string> params;

    bool operator==(const TileConfig&) const = default;
};

struct EncoderConfig {
    std::string actionId;    // "mix_channel" | "mix_input" | "mix_app" | "bright_ctrl"
    std::string source;      // e.g. "Microphone", "Chat", "Game", "Music", "Spotify.exe"
    std::string clickAction = "mute"; // "mute" | "solo" | "none" | "toggle_zero"
    int step = 2;            // legacy (global sensitivity used)
    std::string bus = "auto"; // "auto" | "creator" | "audience" | "both"

    bool operator==(const EncoderConfig&) const = default;
};

struct ButtonActionConfig {
    std::string actionId; // e.g. "nav_next", "nav_prev", "media_play", plugin action id
    std::string label;
    std::map<std::string, std::string> params;

    bool operator==(const ButtonActionConfig&) const = default;
};

struct ButtonSlotsConfig {
    std::optional<ButtonActionConfig> shortPress;
    std::optional<ButtonActionConfig> longPress;
    std::optional<ButtonActionConfig> doubleClick;

    bool operator==(const ButtonSlotsConfig&) const = default;
};

struct PageConfig {
    std::string name;
    std::vector<TileConfig> tiles;
    std::array<std::optional<EncoderConfig>, kEncoderCount> encoders{};
    std::array<ButtonSlotsConfig, kButtonCount> buttons{};

    bool operator==(const PageConfig&) const = default;
};

struct GeneralSettings {
    std::string appTheme = "dark";       // "dark" | "light" | "auto"
    std::string lcdTheme = "midnight";   // "midnight" | "amber" | "nordic" | "emerald" | "daylight"
    std::string lcdFont = "";            // "" = default system font, or font path/id (.ttf/.otf)
    std::string lineOutSource = "audience"; // "audience" | "creator" | "microphone" | "line_in"
    int lcdBrightness = 100;             // 20..100
    int encoderSensitivity = 3;          // 1..10 (3 = ~0.0025/tick, fine control)
    int encoderDeadzoneTicks = 2;        // 0..8 raw ticks deadzone
    float volumeCurveGamma = 1.0f;       // 0.35..3.5 (1.0 = linear, >1 = exponential, <1 = logarithmic)
    bool startWithOs = false;
    bool startMinimized = true;
    bool checkUpdatesOnStartup = true;

    bool operator==(const GeneralSettings&) const = default;
};

struct ParametricEqBand {
    int filterType = 3; // 1=LowCut, 2=HighCut, 3=Peak, 4=LowShelf, 5=HighShelf
    float frequencyHz = 1000.0f;
    float q = 1.4f;
    float gainDb = 0.0f;

    bool operator==(const ParametricEqBand&) const = default;
};

struct AudioDspSettings {
    std::string preset = "radio"; // Active preset ID (e.g. "radio", "flat", "podcast", or custom id)
    std::string presetName = "Voix Radio";
    int gainDb = 38;
    bool gateEnabled = true;
    float gateThresholdDb = -47.0f;
    float gateAttackMs = 2.0f;
    float gateReleaseMs = 80.0f;
    bool compEnabled = true;
    float compThresholdDb = -28.0f;
    float compRatio = 4.0f;
    float compAttackMs = 4.0f;
    float compReleaseMs = 60.0f;
    float compMakeUpDb = 6.0f;
    bool limiterEnabled = true;
    float limiterThresholdDb = -6.0f;
    float limiterAttackMs = 1.0f;
    float limiterReleaseMs = 60.0f;
    std::array<int, 6> eqBands{{2, 1, -2, 1, 3, 2}};
    std::vector<ParametricEqBand> parametricEq; // Up to 6 interactive parametric EQ points

    bool operator==(const AudioDspSettings&) const = default;
};

struct MicDspPreset {
    std::string id;
    std::string name;
    AudioDspSettings settings;

    bool operator==(const MicDspPreset&) const = default;
};

struct BusMixerState {
    std::map<std::string, float> creatorVolumes;
    std::map<std::string, bool>  creatorMutes;
    std::map<std::string, float> audienceVolumes;
    std::map<std::string, bool>  audienceMutes;

    bool operator==(const BusMixerState&) const = default;
};

struct AppConfig {
    int schemaVersion = kConfigSchemaVersion;
    std::string appVersion;
    int activePage = 0;
    GeneralSettings general;
    AudioDspSettings dsp;
    std::vector<MicDspPreset> dspPresets;
    BusMixerState mixer;
    std::vector<PageConfig> pages;

    bool operator==(const AppConfig&) const = default;
};

/// Returns true iff candidate fits inside the 4x3 grid and does not overlap any existing tile (excluding ignoreUid).
bool canPlaceTile(const std::vector<TileConfig>& existing,
                  const TileConfig& candidate,
                  std::string_view ignoreUid = {});

/// Creates a clean default configuration ready for Hercules Stream 200 XLR.
AppConfig makeDefaultConfig();

/// Atomic JSON persistence for config.json in %APPDATA%\OpenStreamControl.
class ConfigStore {
public:
    /// Loads config from file. If missing, generates defaults and saves them.
    /// If corrupted, renames to .corrupt and falls back to defaults.
    static AppConfig loadOrCreateDefault(const std::filesystem::path& filePath,
                                         std::string* warningOrError = nullptr);

    /// Atomically writes config to disk (temp file + rename).
    static bool save(const std::filesystem::path& filePath,
                     const AppConfig& config,
                     std::string* errorOut = nullptr);

    /// Serializes / deserializes AppConfig to/from JSON string (used by WebView2 JSON-RPC).
    static std::string toJsonString(const AppConfig& config);
    static std::optional<AppConfig> fromJsonString(std::string_view jsonText,
                                                   std::string* errorOut = nullptr);
};

} // namespace osc
