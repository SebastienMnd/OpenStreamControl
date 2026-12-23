#pragma once

#include "osc/version.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace osc {

struct UpdateCheckResult {
    bool ok = false;
    bool updateAvailable = false;
    bool noReleasePublished = false;
    std::string currentVersion;
    std::string latestVersion;
    std::string releaseUrl;
    std::string downloadUrl;
    std::string assetName;
    uint64_t    assetSize = 0;
    std::string expectedSha256; // Optional hex digest from SHA256SUMS.txt / .sha256
    std::string releaseNotes;
    std::string error;
};

/// Native Windows HTTPS auto-updater (WinHTTP + SemVer + CNG BCrypt SHA-256 verification).
class Updater {
public:
    /// Queries GitHub Releases API (/repos/<repo>/releases/latest) over HTTPS.
    static UpdateCheckResult checkLatestRelease(std::string_view githubRepo = kGitHubRepo,
                                                const SemVer& current = currentAppVersion());

    /// Pure parser for a GitHub Release JSON payload (exposed for offline unit testing).
    static UpdateCheckResult parseGitHubReleaseJson(std::string_view jsonText,
                                                    const SemVer& current = currentAppVersion());

    /// Parses a SHA256SUMS text file and extracts the 64-char hex digest matching targetAssetName (or first entry).
    static std::string extractSha256ForAsset(std::string_view sumsText, std::string_view targetAssetName);

    /// Computes lowercase 64-char SHA-256 hex digest of a file using Windows CNG (BCrypt).
    static std::string computeFileSha256Hex(const std::filesystem::path& filePath, std::string* errorOut = nullptr);

    /// Downloads an HTTPS file to destPath, optionally verifies its SHA-256 hex digest, and returns true on success.
    static bool downloadAndVerify(std::string_view downloadUrl,
                                  const std::filesystem::path& destPath,
                                  std::string_view expectedSha256Hex = {},
                                  std::string* errorOut = nullptr);

    /// Launches a downloaded installer (.exe) or opens a release URL in the user's default browser.
    static bool launchInstallerOrUrl(std::string_view target);
};

} // namespace osc
