#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace osc {

/// Manages fetching GitHub Store catalogs (plugins & themes), SHA-256 verified zip installation,
/// and local theme storage in %APPDATA%\OpenStreamControl\themes.
class StoreManager {
public:
    static constexpr std::string_view kPluginsCatalogUrl =
        "https://raw.githubusercontent.com/SebastienMnd/OpenStreamControl/main/store/plugins_catalog.json";
    static constexpr std::string_view kThemesCatalogUrl =
        "https://raw.githubusercontent.com/SebastienMnd/OpenStreamControl/main/store/themes_catalog.json";

    /// Fetches a remote JSON catalog over HTTPS WinHTTP; falls back to localFallbackFile if offline/404.
    static std::string fetchCatalogJson(std::string_view remoteUrl,
                                        const std::filesystem::path& localFallbackFile,
                                        bool* usedFallbackOut = nullptr,
                                        std::string* errorOut = nullptr);

    /// Downloads a plugin .zip from downloadUrl, verifies expectedSha256 (if non-empty),
    /// and extracts it into pluginsDir/<pluginId>.
    static bool installPluginArchive(std::string_view downloadUrl,
                                     std::string_view expectedSha256,
                                     std::string_view pluginId,
                                     const std::filesystem::path& pluginsDir,
                                     const std::filesystem::path& tempDir,
                                     std::string* errorOut = nullptr);

    /// Saves a theme JSON object into themesDir/<themeId>.json.
    static bool installThemeJson(std::string_view themeId,
                                 std::string_view themeJson,
                                 const std::filesystem::path& themesDir,
                                 std::string* errorOut = nullptr);

    /// Lists all custom installed theme JSON objects from themesDir as a JSON array string.
    static std::string listInstalledThemesJson(const std::filesystem::path& themesDir);
};

} // namespace osc
