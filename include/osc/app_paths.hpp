#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace osc {

/// Cross-platform user storage paths.
/// Windows:
///   configDir    = %APPDATA%\OpenStreamControl
///   localDataDir = %LOCALAPPDATA%\OpenStreamControl
/// macOS:
///   configDir    = ~/Library/Application Support/OpenStreamControl
///   localDataDir = ~/Library/Caches/OpenStreamControl
/// Linux (XDG):
///   configDir    = $XDG_CONFIG_HOME/OpenStreamControl (or ~/.config/OpenStreamControl)
///   localDataDir = $XDG_STATE_HOME/OpenStreamControl  (or ~/.local/state/OpenStreamControl)
struct AppPaths {
    std::filesystem::path configDir;
    std::filesystem::path localDataDir;
    std::filesystem::path pluginsDir;
    std::filesystem::path logsDir;
    std::filesystem::path configFile;
};

/// Resolves standard OS user directories.
/// If overrideRoot is provided (e.g. for unit tests or portable mode), all paths are placed under it.
AppPaths resolveAppPaths(std::optional<std::filesystem::path> overrideRoot = std::nullopt);

/// Creates configDir, pluginsDir, and logsDir if they do not exist.
bool ensureAppDirectories(const AppPaths& paths, std::string* errorOut = nullptr);

} // namespace osc
