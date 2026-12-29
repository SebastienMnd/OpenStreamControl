#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace osc {

struct SemVer {
    uint16_t major = 0;
    uint16_t minor = 0;
    uint16_t patch = 0;
    std::string prerelease; // empty = stable release (higher precedence than prerelease)

    std::string toString() const {
        std::string out = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
        if (!prerelease.empty()) {
            out += "-" + prerelease;
        }
        return out;
    }

    friend bool operator==(const SemVer&, const SemVer&) = default;

    friend std::strong_ordering operator<=>(const SemVer& a, const SemVer& b) {
        if (auto c = a.major <=> b.major; c != 0) return c;
        if (auto c = a.minor <=> b.minor; c != 0) return c;
        if (auto c = a.patch <=> b.patch; c != 0) return c;
        // SemVer 2.0.0: a release without prerelease has higher precedence than one with prerelease
        if (a.prerelease.empty() && !b.prerelease.empty()) return std::strong_ordering::greater;
        if (!a.prerelease.empty() && b.prerelease.empty()) return std::strong_ordering::less;
        return a.prerelease <=> b.prerelease;
    }
};

inline std::optional<SemVer> parseSemVer(std::string_view input) {
    if (input.empty()) return std::nullopt;
    if (input.front() == 'v' || input.front() == 'V') {
        input.remove_prefix(1);
    }

    // Strip optional build metadata (+...)
    if (auto plus = input.find('+'); plus != std::string_view::npos) {
        input = input.substr(0, plus);
    }

    std::string_view core = input;
    std::string pre;
    if (auto dash = input.find('-'); dash != std::string_view::npos) {
        core = input.substr(0, dash);
        pre = std::string(input.substr(dash + 1));
    }

    auto parsePart = [](std::string_view s, uint16_t& out) -> bool {
        if (s.empty()) return false;
        uint32_t val = 0;
        for (char c : s) {
            if (c < '0' || c > '9') return false;
            val = val * 10u + static_cast<uint32_t>(c - '0');
            if (val > 65535u) return false;
        }
        out = static_cast<uint16_t>(val);
        return true;
    };

    auto d1 = core.find('.');
    if (d1 == std::string_view::npos) return std::nullopt;
    auto d2 = core.find('.', d1 + 1);
    if (d2 == std::string_view::npos) return std::nullopt;
    if (core.find('.', d2 + 1) != std::string_view::npos) return std::nullopt;

    SemVer v;
    if (!parsePart(core.substr(0, d1), v.major)) return std::nullopt;
    if (!parsePart(core.substr(d1 + 1, d2 - d1 - 1), v.minor)) return std::nullopt;
    if (!parsePart(core.substr(d2 + 1), v.patch)) return std::nullopt;
    v.prerelease = std::move(pre);
    return v;
}

inline constexpr uint16_t kAppVersionMajor = 1;
inline constexpr uint16_t kAppVersionMinor = 0;
inline constexpr uint16_t kAppVersionPatch = 5;
inline constexpr std::string_view kAppVersionString = "1.0.5";
inline constexpr std::string_view kAppName = "OpenStreamControl";
inline constexpr std::string_view kGitHubRepo = "SebastienMnd/OpenStreamControl";

inline SemVer currentAppVersion() {
    return SemVer{kAppVersionMajor, kAppVersionMinor, kAppVersionPatch, ""};
}

} // namespace osc
