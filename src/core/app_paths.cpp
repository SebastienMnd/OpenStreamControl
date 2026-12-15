#include "osc/app_paths.hpp"
#include "osc/version.hpp"

#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace osc {

namespace {

#ifdef _WIN32
std::optional<std::filesystem::path> getKnownFolder(REFKNOWNFOLDERID id) {
    PWSTR rawPath = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &rawPath);
    if (FAILED(hr) || !rawPath) {
        if (rawPath) CoTaskMemFree(rawPath);
        return std::nullopt;
    }
    std::filesystem::path result(rawPath);
    CoTaskMemFree(rawPath);
    return result;
}
#else
std::optional<std::filesystem::path> getEnvPath(const char* name) {
    if (const char* v = std::getenv(name); v && *v) {
        return std::filesystem::path(v);
    }
    return std::nullopt;
}
#endif

} // namespace

AppPaths resolveAppPaths(std::optional<std::filesystem::path> overrideRoot) {
    AppPaths out;
    const std::string appDirName(kAppName);

    if (overrideRoot.has_value()) {
        out.configDir = *overrideRoot / "roaming";
        out.localDataDir = *overrideRoot / "local";
    } else {
#ifdef _WIN32
        auto roaming = getKnownFolder(FOLDERID_RoamingAppData);
        auto local = getKnownFolder(FOLDERID_LocalAppData);
        out.configDir = (roaming.value_or(std::filesystem::temp_directory_path())) / appDirName;
        out.localDataDir = (local.value_or(out.configDir)) / appDirName;
#elif defined(__APPLE__)
        auto home = getEnvPath("HOME").value_or(std::filesystem::temp_directory_path());
        out.configDir = home / "Library" / "Application Support" / appDirName;
        out.localDataDir = home / "Library" / "Caches" / appDirName;
#else
        auto home = getEnvPath("HOME").value_or(std::filesystem::temp_directory_path());
        auto xdgConfig = getEnvPath("XDG_CONFIG_HOME").value_or(home / ".config");
        auto xdgState = getEnvPath("XDG_STATE_HOME").value_or(home / ".local" / "state");
        out.configDir = xdgConfig / appDirName;
        out.localDataDir = xdgState / appDirName;
#endif
    }

    out.pluginsDir = out.configDir / "plugins";
    out.logsDir = out.localDataDir / "logs";
    out.configFile = out.configDir / "config.json";
    return out;
}

bool ensureAppDirectories(const AppPaths& paths, std::string* errorOut) {
    std::error_code ec;
    for (const auto& dir : {paths.configDir, paths.localDataDir, paths.pluginsDir, paths.logsDir}) {
        if (!std::filesystem::exists(dir, ec)) {
            std::filesystem::create_directories(dir, ec);
            if (ec) {
                if (errorOut) *errorOut = "Failed to create directory " + dir.string() + ": " + ec.message();
                return false;
            }
        }
    }
    return true;
}

} // namespace osc
