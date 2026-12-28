#pragma once

#include "hsm/types.hpp"
#include "osc/config.hpp"
#include "osc/lcd_theme.hpp"
#include "osc/plugin_manager.hpp"
#include "osc/system_monitor.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace osc {

/// Dynamic live values rendered into native and plugin Tiles on the 480x272 LCD.
struct LiveTileData {
    std::map<std::string, float> audioLevels;  // source name -> real-time peak 0.0f..1.0f
    std::map<std::string, float> audioVolumes; // source name -> active bus volume 0.0f..1.0f
    std::map<std::string, bool>  audioMuted;   // source name -> active bus muted
    std::map<std::string, float> creatorVolumes;
    std::map<std::string, bool>  creatorMuted;
    std::map<std::string, float> audienceVolumes;
    std::map<std::string, bool>  audienceMuted;
    bool isCreatorMode = true;
    bool lineOutMuted  = false;
    std::string lineOutSource = "audience";
    int lcdBrightness  = 100;
    bool mediaPlaying  = false;
    std::string mediaTitle  = "Aucun media";
    std::string mediaArtist = "";
    // System telemetry, stopwatch, page & active mic DSP preset
    SystemTelemetry telemetry;
    bool timerRunning = false;
    uint64_t timerElapsedMs = 0;
    std::string activeMicPresetName = "Voix Radio";
    bool micGateEnabled = true;
    bool micCompEnabled = true;
    bool micLimiterEnabled = true;
    // Optional plugin/custom tile content: tile uid -> {mainValue, subtitle}
    std::map<std::string, std::pair<std::string, std::string>> customText;
    // Structured JSON-RPC 2.0 plugin tile states: tile uid -> PluginTileState
    std::map<std::string, PluginTileState> pluginTiles;
};

/// Descriptor for a system or custom TrueType/OpenType font usable on the Stream 200 XLR LCD.
struct LcdFontInfo {
    std::string id;          // Stable identifier (regular font path or display key)
    std::string name;        // Human-readable family name (e.g. "Segoe UI", "Consolas")
    std::string regularPath; // Full path to regular .ttf/.otf file
    std::string boldPath;    // Optional full path to bold .ttf/.otf file
};

/// 480x272 Blend2D compositor for the 4x3 (max 12 Tiles) Stream 200 XLR LCD.
class TileCompositor {
public:
    TileCompositor();
    ~TileCompositor();

    TileCompositor(const TileCompositor&) = delete;
    TileCompositor& operator=(const TileCompositor&) = delete;

    /// Switches the active LCD font (empty string = default system font, or font id / .ttf/.otf path).
    /// Returns true if a valid font face is active after the call.
    bool setFont(std::string_view fontIdOrPath);

    /// Enumerates installed system TrueType/OpenType fonts available for the Stream 200 XLR LCD.
    static std::vector<LcdFontInfo> listAvailableFonts();

    /// Renders the given page using the chosen LCD theme and live values into a 261,120-byte RGB565 buffer.
    /// Returns true if rendering succeeded.
    bool renderPage(const PageConfig& page,
                    const LcdTheme& theme,
                    const LiveTileData& live,
                    int activePageIndex,
                    int totalPages,
                    std::vector<uint8_t>& outRgb565,
                    int brightnessPercent = 100);

    /// Packs 8-bit R, G, B into 16-bit RGB565 (little-endian wire format for Stream 200 XLR).
    static constexpr uint16_t packRgb565(uint8_t r, uint8_t g, uint8_t b) noexcept {
        return static_cast<uint16_t>(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
    }

    /// Returns true if a system TTF font was successfully loaded for crisp text rendering.
    [[nodiscard]] bool hasFont() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace osc
