#include "osc_plugin_sdk.hpp"

#include <algorithm>
#include <condition_variable>
#include <format>
#include <mutex>
#include <optional>
#include <thread>

namespace {

using namespace osc::sdk;

std::string getP(const std::map<std::string, std::string>& p, const char* k, const char* def = "") {
    auto it = p.find(k);
    return (it != p.end() && !it->second.empty()) ? it->second : def;
}

/// Minimal synchronous OBS WebSocket v5 client built on native Windows WinHTTP WebSocket + CNG SHA-256.
class ObsWsClient {
public:
    ~ObsWsClient() { close(); }

    bool connect(const std::string& host, int port, const std::string& password, std::string& errOut) {
        close();
        hSession_ = WinHttpOpen(L"OpenStreamControl-OBS/1.0",
                                WINHTTP_ACCESS_TYPE_NO_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession_) { errOut = "WinHttpOpen echoue"; return false; }
        WinHttpSetTimeouts(hSession_, 2500, 2500, 2500, 2500);

        hConnect_ = WinHttpConnect(hSession_, utf8ToWide(host).c_str(), static_cast<INTERNET_PORT>(port), 0);
        if (!hConnect_) { close(); errOut = "OBS hors ligne"; return false; }

        HINTERNET hReq = WinHttpOpenRequest(hConnect_, L"GET", L"/", nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (!hReq) { close(); errOut = "OpenRequest echoue"; return false; }

        if (!WinHttpSetOption(hReq, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0)) {
            WinHttpCloseHandle(hReq); close(); errOut = "Upgrade WS echoue"; return false;
        }
        if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) ||
            !WinHttpReceiveResponse(hReq, nullptr)) {
            WinHttpCloseHandle(hReq); close(); errOut = "OBS WebSocket inaccessible"; return false;
        }

        hWs_ = WinHttpWebSocketCompleteUpgrade(hReq, 0);
        WinHttpCloseHandle(hReq);
        if (!hWs_) { close(); errOut = "Handshake WS echoue"; return false; }

        // 1. Read op=0 Hello
        auto helloOpt = recvJson();
        if (!helloOpt || helloOpt->value("op", -1) != 0) {
            close(); errOut = "Hello OBS invalide"; return false;
        }

        // 2. Build op=1 Identify (with optional SHA-256 auth)
        json idData = {{"rpcVersion", 1}, {"eventSubscriptions", 0}};
        const auto& hd = (*helloOpt)["d"];
        if (hd.contains("authentication") && hd["authentication"].is_object()) {
            const std::string salt = hd["authentication"].value("salt", "");
            const std::string challenge = hd["authentication"].value("challenge", "");
            const std::string secret = sha256Base64(password + salt);
            const std::string auth = sha256Base64(secret + challenge);
            idData["authentication"] = auth;
        }
        if (!sendJson({{"op", 1}, {"d", idData}})) {
            close(); errOut = "Envoi Identify echoue"; return false;
        }

        // 3. Read op=2 Identified
        auto idResp = recvJson();
        if (!idResp || idResp->value("op", -1) != 2) {
            close(); errOut = "Mot de passe OBS invalide"; return false;
        }
        return true;
    }

    std::optional<json> request(const std::string& reqType, const json& reqData = json::object()) {
        const std::string reqId = std::to_string(++reqSeq_);
        json pkt = {
            {"op", 6},
            {"d", {
                {"requestType", reqType},
                {"requestId", reqId},
                {"requestData", reqData}
            }}
        };
        if (!sendJson(pkt)) return std::nullopt;
        for (int tries = 0; tries < 6; ++tries) {
            auto r = recvJson();
            if (!r) return std::nullopt;
            if (r->value("op", -1) == 7 && (*r)["d"].value("requestId", "") == reqId) {
                return (*r)["d"];
            }
        }
        return std::nullopt;
    }

    void close() {
        if (hWs_) {
            WinHttpWebSocketClose(hWs_, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
            WinHttpCloseHandle(hWs_);
            hWs_ = nullptr;
        }
        if (hConnect_) { WinHttpCloseHandle(hConnect_); hConnect_ = nullptr; }
        if (hSession_) { WinHttpCloseHandle(hSession_); hSession_ = nullptr; }
    }

private:
    bool sendJson(const json& j) {
        if (!hWs_) return false;
        std::string s = j.dump();
        DWORD err = WinHttpWebSocketSend(hWs_, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                         s.data(), static_cast<DWORD>(s.size()));
        return err == ERROR_SUCCESS;
    }

    std::optional<json> recvJson() {
        if (!hWs_) return std::nullopt;
        std::string msg;
        char buf[4096];
        while (true) {
            DWORD bytesRead = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE bType{};
            DWORD err = WinHttpWebSocketReceive(hWs_, buf, sizeof(buf), &bytesRead, &bType);
            if (err != ERROR_SUCCESS) return std::nullopt;
            if (bType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return std::nullopt;
            msg.append(buf, bytesRead);
            if (bType == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) break;
        }
        try { return json::parse(msg); } catch (...) { return std::nullopt; }
    }

    HINTERNET hSession_ = nullptr;
    HINTERNET hConnect_ = nullptr;
    HINTERNET hWs_      = nullptr;
    int reqSeq_ = 0;
};

} // namespace

int main() {
    PluginApp app;
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<TileBinding> tiles;
    bool stop = false;
    bool wake = false;

    std::thread worker([&]() {
        while (true) {
            std::vector<TileBinding> localTiles;
            int intervalSec = 3;
            {
                std::unique_lock<std::mutex> lk(mtx);
                localTiles = tiles;
                for (const auto& t : localTiles) {
                    try {
                        int v = std::stoi(getP(t.params, "refreshSec", "3"));
                        if (v >= 1) intervalSec = std::min(intervalSec, v);
                    } catch (...) {}
                }
            }

            for (const auto& t : localTiles) {
                const std::string host = getP(t.params, "host", "127.0.0.1");
                int port = 4455;
                try { port = std::stoi(getP(t.params, "port", "4455")); } catch (...) {}
                const std::string pass = getP(t.params, "password");

                ObsWsClient ws;
                std::string err;
                if (!ws.connect(host, port, pass, err)) {
                    app.updateTile(t.tileUid, "OBS STUDIO", "OFFLINE", err, "OFF", "#94A3B8", -1.0f);
                    continue;
                }

                std::string scene = "--";
                bool streaming = false;
                bool recording = false;

                if (auto r = ws.request("GetCurrentProgramScene"); r && r->contains("responseData")) {
                    scene = (*r)["responseData"].value("currentProgramSceneName", "--");
                }
                if (auto r = ws.request("GetStreamStatus"); r && r->contains("responseData")) {
                    streaming = (*r)["responseData"].value("outputActive", false);
                }
                if (auto r = ws.request("GetRecordStatus"); r && r->contains("responseData")) {
                    recording = (*r)["responseData"].value("outputActive", false);
                }

                const char* badge = (streaming && recording) ? "LIVE+R"
                                  : streaming ? "LIVE"
                                  : recording ? "REC" : "PRET";
                const char* acc   = streaming ? "#EF4444"
                                  : recording ? "#F59E0B" : "#10B981";
                const std::string sub = streaming ? "En direct"
                                      : recording ? "Enregistrement" : "Connecte";
                app.updateTile(t.tileUid, "OBS STUDIO", scene, sub, badge, acc, -1.0f);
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
        const std::string host = getP(params, "host", "127.0.0.1");
        int port = 4455;
        try { port = std::stoi(getP(params, "port", "4455")); } catch (...) {}
        const std::string pass = getP(params, "password");

        ObsWsClient ws;
        std::string err;
        if (!ws.connect(host, port, pass, err)) {
            app.log("error", "OBS action " + actionId + ": " + err);
            return;
        }

        if (actionId == "set_scene") {
            const std::string sc = getP(params, "sceneName");
            if (!sc.empty()) ws.request("SetCurrentProgramScene", {{"sceneName", sc}});
        } else if (actionId == "toggle_stream") {
            ws.request("ToggleStream");
        } else if (actionId == "toggle_record") {
            ws.request("ToggleRecord");
        } else if (actionId == "toggle_mute") {
            const std::string inp = getP(params, "inputName", "Mic/Aux");
            ws.request("ToggleInputMute", {{"inputName", inp}});
        }

        {
            std::lock_guard<std::mutex> lk(mtx);
            wake = true;
        }
        cv.notify_one();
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
