#include "osc_plugin_sdk.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>
#include <sstream>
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

std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/// Anonymous Twitch IRC over WinHTTP WebSocket (wss://irc-ws.chat.twitch.tv:443) — zero OAuth required for public chat!
void runTwitchChatLoop(std::atomic<bool>& stopFlag,
                       std::mutex& mtx,
                       std::vector<TileBinding>& sharedTiles,
                       PluginApp& app) {
    std::string activeChannel;
    std::deque<std::string> history;

    auto pushHistory = [&](const std::string& ch, const char* badge, const char* acc) {
        std::vector<TileBinding> chatTiles;
        {
            std::lock_guard<std::mutex> lk(mtx);
            for (const auto& t : sharedTiles) {
                if (t.widgetId == "live_chat") chatTiles.push_back(t);
            }
        }
        std::vector<std::string> lines(history.begin(), history.end());
        if (lines.empty()) lines.push_back("En attente de messages...");
        for (const auto& t : chatTiles) {
            app.updateTile(t.tileUid, "CHAT #" + ch, "", "", badge, acc, -1.0f, lines);
        }
    };

    while (!stopFlag.load()) {
        std::string wantChannel;
        {
            std::lock_guard<std::mutex> lk(mtx);
            for (const auto& t : sharedTiles) {
                if (t.widgetId == "live_chat") {
                    wantChannel = toLowerAscii(getP(t.params, "channel"));
                    break;
                }
            }
        }

        if (wantChannel.empty()) {
            activeChannel.clear();
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        if (wantChannel != activeChannel) {
            activeChannel = wantChannel;
            history.clear();
            pushHistory(activeChannel, "CONN", "#9146FF");
        }

        HINTERNET hSession = WinHttpOpen(L"OpenStreamControl-TwitchChat/1.0",
                                         WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) { std::this_thread::sleep_for(std::chrono::seconds(3)); continue; }
        WinHttpSetTimeouts(hSession, 5000, 5000, 5000, 15000);

        HINTERNET hConnect = WinHttpConnect(hSession, L"irc-ws.chat.twitch.tv", INTERNET_DEFAULT_HTTPS_PORT, 0);
        HINTERNET hReq = hConnect ? WinHttpOpenRequest(hConnect, L"GET", L"/", nullptr,
                                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                       WINHTTP_FLAG_SECURE) : nullptr;
        HINTERNET hWs = nullptr;
        if (hReq &&
            WinHttpSetOption(hReq, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) &&
            WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
            WinHttpReceiveResponse(hReq, nullptr)) {
            hWs = WinHttpWebSocketCompleteUpgrade(hReq, 0);
        }
        if (hReq) WinHttpCloseHandle(hReq);

        if (!hWs) {
            pushHistory(activeChannel, "ERR", "#EF4444");
            if (hConnect) WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            std::this_thread::sleep_for(std::chrono::seconds(4));
            continue;
        }

        auto wsSend = [&](const std::string& txt) {
            WinHttpWebSocketSend(hWs, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                 const_cast<char*>(txt.data()), static_cast<DWORD>(txt.size()));
        };

        wsSend("CAP REQ :twitch.tv/tags\r\n");
        wsSend("PASS SCHMOOPIIE\r\n");
        wsSend("NICK justinfan58321\r\n");
        wsSend("JOIN #" + activeChannel + "\r\n");
        pushHistory(activeChannel, "LIVE", "#9146FF");

        char buf[4096];
        std::string frameBuf;
        while (!stopFlag.load()) {
            // Check if channel changed or chat tile was removed
            std::string curWant;
            {
                std::lock_guard<std::mutex> lk(mtx);
                for (const auto& t : sharedTiles) {
                    if (t.widgetId == "live_chat") {
                        curWant = toLowerAscii(getP(t.params, "channel"));
                        break;
                    }
                }
            }
            if (curWant != activeChannel) break;

            DWORD bytesRead = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE bType{};
            DWORD err = WinHttpWebSocketReceive(hWs, buf, sizeof(buf), &bytesRead, &bType);
            if (err == ERROR_WINHTTP_TIMEOUT) continue;
            if (err != ERROR_SUCCESS || bType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) break;

            frameBuf.append(buf, bytesRead);
            if (bType != WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) continue;

            std::istringstream iss(frameBuf);
            frameBuf.clear();
            std::string line;
            bool dirty = false;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.starts_with("PING ")) {
                    wsSend("PONG " + line.substr(5) + "\r\n");
                    continue;
                }
                const auto privPos = line.find(" PRIVMSG #");
                if (privPos == std::string::npos) continue;

                // Extract display-name tag if present, otherwise IRC nick
                std::string user = "viewer";
                const auto dnPos = line.find("display-name=");
                if (dnPos != std::string::npos && dnPos < privPos) {
                    const auto dnEnd = line.find(';', dnPos);
                    if (dnEnd != std::string::npos && dnEnd > dnPos + 13) {
                        user = line.substr(dnPos + 13, dnEnd - (dnPos + 13));
                    }
                } else {
                    const auto bang = line.find('!');
                    const auto colon = line.rfind(':', bang);
                    if (bang != std::string::npos && colon != std::string::npos && bang > colon + 1) {
                        user = line.substr(colon + 1, bang - colon - 1);
                    }
                }

                const auto msgColon = line.find(" :", privPos);
                if (msgColon == std::string::npos) continue;
                std::string text = line.substr(msgColon + 2);
                if (text.empty()) continue;

                history.push_back(user + ": " + text);
                while (history.size() > 8) history.pop_front();
                dirty = true;
            }
            if (dirty) pushHistory(activeChannel, "LIVE", "#9146FF");
        }

        WinHttpWebSocketClose(hWs, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
        WinHttpCloseHandle(hWs);
        if (hConnect) WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
    }
}

} // namespace

int main() {
    PluginApp app;
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<TileBinding> tiles;
    std::atomic<bool> stopAtomic{false};
    bool stop = false;
    bool wake = false;
    std::string refreshedAccessToken;
    std::string refreshedRefreshToken;

    auto tryRefreshTwitch = [&](const std::map<std::string, std::string>& p) -> std::string {
        std::string ref;
        {
            std::lock_guard<std::mutex> lk(mtx);
            ref = refreshedRefreshToken.empty() ? getP(p, "refreshToken") : refreshedRefreshToken;
        }
        std::string wrk = getP(p, "oauthWorkerUrl");
        if (ref.empty() || wrk.empty()) return {};
        while (!wrk.empty() && wrk.back() == '/') wrk.pop_back();
        auto r = httpRequest("POST", wrk + "/twitch/refresh", json{{"refresh_token", ref}}.dump(), {}, 5000);
        if (!r.ok) return {};
        try {
            auto j = json::parse(r.body);
            std::string nt = j.value("access_token", "");
            std::string nr = j.value("refresh_token", "");
            if (!nt.empty()) {
                std::lock_guard<std::mutex> lk(mtx);
                refreshedAccessToken = nt;
                if (!nr.empty()) refreshedRefreshToken = nr;
                return nt;
            }
        } catch (...) {}
        return {};
    };

    auto twitchHttp = [&](const std::string& method, const std::string& url,
                          const std::string& body, const std::map<std::string, std::string>& p,
                          const std::vector<std::pair<std::string, std::string>>& hdrs,
                          int timeoutMs = 5000) -> HttpResponse {
        std::string rawTok = getP(p, "accessToken");
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (!refreshedAccessToken.empty()) rawTok = refreshedAccessToken;
        }
        auto res = httpRequest(method, url, body, bearer(rawTok), timeoutMs, false, hdrs);
        if (res.statusCode == 401) {
            std::string nt = tryRefreshTwitch(p);
            if (!nt.empty()) {
                res = httpRequest(method, url, body, bearer(nt), timeoutMs, false, hdrs);
            }
        }
        return res;
    };

    std::thread chatWorker([&]() {
        runTwitchChatLoop(stopAtomic, mtx, tiles, app);
    });

    std::thread worker([&]() {
        while (true) {
            std::vector<TileBinding> localTiles;
            int intervalSec = 20;
            {
                std::unique_lock<std::mutex> lk(mtx);
                localTiles = tiles;
                for (const auto& t : localTiles) {
                    if (t.widgetId == "live_chat") continue;
                    try {
                        int v = std::stoi(getP(t.params, "refreshSec", "20"));
                        if (v >= 10) intervalSec = std::min(intervalSec, v);
                    } catch (...) {}
                }
            }

            for (const auto& t : localTiles) {
                if (t.widgetId == "live_chat") continue;

                const std::string cid = getP(t.params, "clientId");
                const std::string tok = bearer(getP(t.params, "accessToken"));
                if (cid.empty() || tok.empty()) {
                    app.updateTile(t.tileUid, "TWITCH", "CONFIG", "Client-ID + Token", "CFG", "#9146FF", -1.0f);
                    continue;
                }
                const std::vector<std::pair<std::string, std::string>> hdrs = {{"Client-Id", cid}};

                if (t.widgetId == "stream_info") {
                    const std::string ch = getP(t.params, "channel");
                    if (ch.empty()) {
                        app.updateTile(t.tileUid, "TWITCH", "CONFIG", "Nom chaine", "CFG", "#9146FF", -1.0f);
                        continue;
                    }
                    const std::string url = "https://api.twitch.tv/helix/streams?user_login=" + urlEncode(ch);
                    const auto res = twitchHttp("GET", url, {}, t.params, hdrs, 5000);
                    if (!res.ok) {
                        app.updateTile(t.tileUid, "TWITCH", "ERR", res.error, "ERR", "#EF4444", -1.0f);
                        continue;
                    }
                    try {
                        auto j = json::parse(res.body);
                        const auto& arr = j.at("data");
                        if (arr.is_array() && !arr.empty()) {
                            const auto& s = arr[0];
                            const int viewers = s.value("viewer_count", 0);
                            const std::string game = s.value("game_name", "En direct");
                            app.updateTile(t.tileUid, ch, std::to_string(viewers), game, "LIVE", "#9146FF", -1.0f);
                        } else {
                            app.updateTile(t.tileUid, ch, "OFFLINE", "Hors ligne", "OFF", "#94A3B8", -1.0f);
                        }
                    } catch (const std::exception& e) {
                        app.updateTile(t.tileUid, "TWITCH", "ERR", "JSON", "ERR", "#EF4444", -1.0f);
                        app.log("warn", e.what());
                    }
                } else if (t.widgetId == "follower_count") {
                    const std::string bid = getP(t.params, "broadcasterId");
                    if (bid.empty()) {
                        app.updateTile(t.tileUid, "FOLLOWERS", "CONFIG", "Broadcaster ID", "CFG", "#9146FF", -1.0f);
                        continue;
                    }
                    const std::string url = "https://api.twitch.tv/helix/channels/followers?broadcaster_id=" + urlEncode(bid) + "&first=1";
                    const auto res = twitchHttp("GET", url, {}, t.params, hdrs, 5000);
                    if (!res.ok) {
                        app.updateTile(t.tileUid, "FOLLOWERS", "ERR", res.error, "ERR", "#EF4444", -1.0f);
                        continue;
                    }
                    try {
                        auto j = json::parse(res.body);
                        const int total = j.value("total", 0);
                        app.updateTile(t.tileUid, "FOLLOWERS", std::to_string(total), "Twitch", "TW", "#9146FF", -1.0f);
                    } catch (const std::exception& e) {
                        app.updateTile(t.tileUid, "FOLLOWERS", "ERR", "JSON", "ERR", "#EF4444", -1.0f);
                        app.log("warn", e.what());
                    }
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
        const std::string cid = getP(params, "clientId");
        const std::string tok = bearer(getP(params, "accessToken"));
        const std::string bid = getP(params, "broadcasterId");
        if (cid.empty() || tok.empty() || bid.empty()) return;
        const std::vector<std::pair<std::string, std::string>> hdrs = {{"Client-Id", cid}};

        if (actionId == "create_marker") {
            json body = {{"user_id", bid}, {"description", getP(params, "description", "Moment fort")}};
            auto res = twitchHttp("POST", "https://api.twitch.tv/helix/streams/markers", body.dump(), params, hdrs, 6000);
            if (!res.ok) app.log("error", "Twitch marker: " + res.error);
        } else if (actionId == "create_clip") {
            auto res = twitchHttp("POST", "https://api.twitch.tv/helix/clips?broadcaster_id=" + urlEncode(bid), "{}", params, hdrs, 6000);
            if (!res.ok) app.log("error", "Twitch clip: " + res.error);
        } else if (actionId == "run_ad") {
            int len = 60;
            try { len = std::stoi(getP(params, "length", "60")); } catch (...) {}
            json body = {{"broadcaster_id", bid}, {"length", len}};
            auto res = twitchHttp("POST", "https://api.twitch.tv/helix/channels/commercial", body.dump(), params, hdrs, 6000);
            if (!res.ok) app.log("error", "Twitch ad: " + res.error);
        }
    });

    app.onShutdown([&]() {
        stopAtomic.store(true);
        {
            std::lock_guard<std::mutex> lk(mtx);
            stop = true;
        }
        cv.notify_one();
    });

    app.run();
    stopAtomic.store(true);
    if (worker.joinable()) worker.join();
    if (chatWorker.joinable()) chatWorker.join();
    return 0;
}
