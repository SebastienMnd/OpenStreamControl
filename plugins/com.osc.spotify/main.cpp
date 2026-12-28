#include "osc_plugin_sdk.hpp"

#include <algorithm>
#include <condition_variable>
#include <format>
#include <mutex>
#include <thread>

namespace {

using namespace osc::sdk;

std::string getP(const std::map<std::string, std::string>& p, const char* k, const char* def = "") {
    auto it = p.find(k);
    return (it != p.end() && !it->second.empty()) ? it->second : def;
}

std::string bearer(std::string tok) {
    if (tok.empty()) return {};
    if (tok.starts_with("Bearer ")) return tok;
    return "Bearer " + tok;
}

void sendMediaKey(WORD vk) {
    INPUT in[2]{};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wVk = vk;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

} // namespace

int main() {
    PluginApp app;
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<TileBinding> tiles;
    bool stop = false;
    bool wake = false;
    bool isPlayingCached = false;
    int spotifyVolume = 70;
    std::string lastTrackId;
    std::string refreshedAccessToken;

    auto tryRefreshSpotify = [&](const std::map<std::string, std::string>& p) -> std::string {
        const std::string ref = getP(p, "refreshToken");
        std::string wrk = getP(p, "oauthWorkerUrl");
        if (ref.empty() || wrk.empty()) return {};
        while (!wrk.empty() && wrk.back() == '/') wrk.pop_back();
        auto r = httpRequest("POST", wrk + "/spotify/refresh", json{{"refresh_token", ref}}.dump(), {}, 5000);
        if (!r.ok) return {};
        try {
            auto j = json::parse(r.body);
            std::string nt = j.value("access_token", "");
            if (!nt.empty()) {
                std::lock_guard<std::mutex> lk(mtx);
                refreshedAccessToken = nt;
                return nt;
            }
        } catch (...) {}
        return {};
    };

    std::thread worker([&]() {
        while (true) {
            std::vector<TileBinding> localTiles;
            int intervalSec = 4;
            {
                std::unique_lock<std::mutex> lk(mtx);
                localTiles = tiles;
                for (const auto& t : localTiles) {
                    try {
                        int v = std::stoi(getP(t.params, "refreshSec", "4"));
                        if (v >= 2) intervalSec = std::min(intervalSec, v);
                    } catch (...) {}
                }
            }

            for (const auto& t : localTiles) {
                std::string rawTok;
                {
                    std::lock_guard<std::mutex> lk(mtx);
                    rawTok = !refreshedAccessToken.empty() ? refreshedAccessToken : getP(t.params, "accessToken");
                }
                const std::string tok = bearer(rawTok);
                if (tok.empty()) {
                    app.updateTile(t.tileUid, "SPOTIFY", "CONFIG", "OAuth Token", "CFG", "#1DB954", -1.0f);
                    continue;
                }

                auto res = httpRequest("GET", "https://api.spotify.com/v1/me/player", {}, tok, 4500);
                if (res.statusCode == 401) {
                    const std::string nt = tryRefreshSpotify(t.params);
                    if (!nt.empty()) {
                        res = httpRequest("GET", "https://api.spotify.com/v1/me/player", {}, bearer(nt), 4500);
                    }
                }
                if (res.statusCode == 204) {
                    app.updateTile(t.tileUid, "SPOTIFY", "En veille", "Aucune lecture", "IDLE", "#94A3B8", -1.0f);
                    continue;
                }
                if (!res.ok) {
                    app.updateTile(t.tileUid, "SPOTIFY", "ERR", res.error, "ERR", "#EF4444", -1.0f);
                    continue;
                }

                try {
                    auto j = json::parse(res.body);
                    const bool playing = j.value("is_playing", false);
                    const int progMs   = j.value("progress_ms", 0);
                    std::string title  = "Spotify";
                    std::string artist;
                    int durMs = 1;
                    std::string trackId;

                    if (j.contains("item") && j["item"].is_object()) {
                        const auto& item = j["item"];
                        title = item.value("name", "Spotify");
                        durMs = std::max(1, item.value("duration_ms", 1));
                        trackId = item.value("id", "");
                        if (item.contains("artists") && item["artists"].is_array() && !item["artists"].empty()) {
                            artist = item["artists"][0].value("name", "");
                        }
                    }
                    if (j.contains("device") && j["device"].is_object() && j["device"].contains("volume_percent") && j["device"]["volume_percent"].is_number()) {
                        std::lock_guard<std::mutex> lk(mtx);
                        spotifyVolume = std::clamp(j["device"]["volume_percent"].get<int>(), 0, 100);
                    }
                    {
                        std::lock_guard<std::mutex> lk(mtx);
                        isPlayingCached = playing;
                        lastTrackId = trackId;
                    }

                    const float prog = std::clamp(static_cast<float>(progMs) / static_cast<float>(durMs), 0.0f, 1.0f);
                    app.updateTile(t.tileUid, "SPOTIFY", title, artist, playing ? "PLAY" : "PAUSE",
                                   playing ? "#1DB954" : "#94A3B8", prog);
                } catch (const std::exception& e) {
                    app.updateTile(t.tileUid, "SPOTIFY", "ERR", "JSON", "ERR", "#EF4444", -1.0f);
                    app.log("warn", e.what());
                }
            }

            std::unique_lock<std::mutex> lk(mtx);
            cv.wait_for(lk, std::chrono::seconds(intervalSec), [&]() { return stop || wake; });
            if (stop) break;
            wake = false;
        }
    });

    app.onConfig([&](const std::map<std::string, std::string>&, const std::vector<TileBinding>& nextTiles) {
        {
            std::lock_guard<std::mutex> lk(mtx);
            tiles = nextTiles;
            wake = true;
        }
        cv.notify_one();
    });

    app.onAction([&](const std::string& actionId, const std::string&, const std::map<std::string, std::string>& params) {
        if (actionId != "playback") return;
        const std::string cmd = getP(params, "command", "play_pause");
        const std::string tok = bearer(getP(params, "accessToken"));

        if (tok.empty()) {
            if (cmd == "next")           sendMediaKey(VK_MEDIA_NEXT_TRACK);
            else if (cmd == "previous")  sendMediaKey(VK_MEDIA_PREV_TRACK);
            else if (cmd == "play_pause") sendMediaKey(VK_MEDIA_PLAY_PAUSE);
            return;
        }

        if (cmd == "next") {
            httpRequest("POST", "https://api.spotify.com/v1/me/player/next", "{}", tok, 4000);
        } else if (cmd == "previous") {
            httpRequest("POST", "https://api.spotify.com/v1/me/player/previous", "{}", tok, 4000);
        } else if (cmd == "play_pause") {
            bool wasPlaying = false;
            { std::lock_guard<std::mutex> lk(mtx); wasPlaying = isPlayingCached; }
            httpRequest("PUT", wasPlaying ? "https://api.spotify.com/v1/me/player/pause"
                                          : "https://api.spotify.com/v1/me/player/play", "{}", tok, 4000);
        } else if (cmd == "like_track") {
            std::string tid;
            { std::lock_guard<std::mutex> lk(mtx); tid = lastTrackId; }
            if (!tid.empty()) {
                httpRequest("PUT", "https://api.spotify.com/v1/me/tracks?ids=" + urlEncode(tid), "{}", tok, 4000);
            }
        }
        {
            std::lock_guard<std::mutex> lk(mtx);
            wake = true;
        }
        cv.notify_one();
    });

    app.onEncoder([&](const std::string& actionId, int delta, bool pressed, const std::map<std::string, std::string>& params) {
        if (actionId != "volume_enc") return;
        const std::string tok = bearer(getP(params, "accessToken"));
        if (pressed) {
            if (tok.empty()) { sendMediaKey(VK_MEDIA_PLAY_PAUSE); return; }
            bool wasPlaying = false;
            { std::lock_guard<std::mutex> lk(mtx); wasPlaying = isPlayingCached; }
            httpRequest("PUT", wasPlaying ? "https://api.spotify.com/v1/me/player/pause"
                                          : "https://api.spotify.com/v1/me/player/play", "{}", tok, 4000);
            return;
        }
        if (delta != 0 && !tok.empty()) {
            int nextVol = 70;
            {
                std::lock_guard<std::mutex> lk(mtx);
                spotifyVolume = std::clamp(spotifyVolume + delta * 3, 0, 100);
                nextVol = spotifyVolume;
            }
            httpRequest("PUT", "https://api.spotify.com/v1/me/player/volume?volume_percent=" + std::to_string(nextVol), "{}", tok, 4000);
        }
    });

    app.onShutdown([&]() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            stop = true;
        }
        cv.notify_one();
    });

    app.run();
    if (worker.joinable()) worker.join();
    return 0;
}
