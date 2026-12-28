#pragma once

#include <map>
#include <string>
#include <string_view>

namespace osc {

/// Default Cloudflare OAuth Worker URL (users can override per-plugin or self-host oauth-worker/).
inline constexpr std::string_view kDefaultOAuthWorkerUrl = "https://openstreamcontrol-oauth.s-bastien-mand.workers.dev";

struct OAuthResult {
    bool ok = false;
    std::string error;
    std::string account;
    std::map<std::string, std::string> settingsPatch; // keys to merge into plugin settings
};

/// 1-click OAuth 2.0 helper for Desktop plugins (Discord IPC + Twitch/Spotify Browser Loopback).
class OAuthClient {
public:
    /// Runs 1-click browser OAuth via Cloudflare Worker + temporary 127.0.0.1 loopback callback.
    /// Supported providers: "twitch", "spotify".
    static OAuthResult runBrowserFlow(std::string_view provider, std::string_view workerBaseUrl);

    /// Runs 1-click Discord Local RPC IPC OAuth (native Discord popup + Worker token exchange).
    static OAuthResult runDiscordIpcFlow(std::string_view workerBaseUrl);
};

} // namespace osc
