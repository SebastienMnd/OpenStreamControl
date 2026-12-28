#include "osc_plugin_sdk.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace osc::sdk;

std::string jsonStr(const json& j, const char* key, const char* def = "") {
    if (!j.is_object()) return def;
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return def;
    return it->get<std::string>();
}

bool jsonBool(const json& j, const char* key, bool def = false) {
    if (!j.is_object()) return def;
    auto it = j.find(key);
    if (it == j.end() || !it->is_boolean()) return def;
    return it->get<bool>();
}

std::string getP(const std::map<std::string, std::string>& p, const char* k, const char* def = "") {
    auto it = p.find(k);
    return (it != p.end() && !it->second.empty()) ? it->second : def;
}

std::filesystem::path tokenCachePath() {
    wchar_t* env = nullptr;
    size_t len = 0;
    if (_wdupenv_s(&env, &len, L"APPDATA") == 0 && env) {
        std::filesystem::path p(env);
        free(env);
        return p / "OpenStreamControl" / "discord_rpc_token.json";
    }
    return std::filesystem::temp_directory_path() / "osc_discord_rpc_token.json";
}

std::string loadCachedToken(const std::string& clientId) {
    std::ifstream ifs(tokenCachePath(), std::ios::binary);
    if (!ifs.is_open()) return {};
    try {
        json j;
        ifs >> j;
        if (j.value("clientId", "") == clientId) {
            return j.value("accessToken", "");
        }
    } catch (...) {}
    return {};
}

void saveCachedToken(const std::string& clientId, const std::string& token) {
    try {
        auto p = tokenCachePath();
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
        std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
        ofs << json{{"clientId", clientId}, {"accessToken", token}}.dump(2);
    } catch (...) {}
}

WORD parseVk(std::string tok) {
    for (char& c : tok) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (tok == "CTRL" || tok == "CONTROL") return VK_CONTROL;
    if (tok == "SHIFT") return VK_SHIFT;
    if (tok == "ALT")   return VK_MENU;
    if (tok == "WIN" || tok == "META") return VK_LWIN;
    if (tok.size() == 1 && ((tok[0] >= 'A' && tok[0] <= 'Z') || (tok[0] >= '0' && tok[0] <= '9'))) {
        return static_cast<WORD>(tok[0]);
    }
    if (tok.size() >= 2 && tok[0] == 'F') {
        try {
            int n = std::stoi(tok.substr(1));
            if (n >= 1 && n <= 24) return static_cast<WORD>(VK_F1 + (n - 1));
        } catch (...) {}
    }
    return 0;
}

void sendHotkeyCombo(const std::string& combo) {
    std::vector<WORD> vks;
    std::stringstream ss(combo);
    std::string part;
    while (std::getline(ss, part, '+')) {
        part.erase(std::remove_if(part.begin(), part.end(), ::isspace), part.end());
        WORD vk = parseVk(part);
        if (vk) vks.push_back(vk);
    }
    if (vks.empty()) return;

    std::vector<INPUT> inputs;
    inputs.reserve(vks.size() * 2);
    for (WORD vk : vks) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        inputs.push_back(in);
    }
    for (auto it = vks.rbegin(); it != vks.rend(); ++it) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = *it;
        in.ki.dwFlags = KEYEVENTF_KEYUP;
        inputs.push_back(in);
    }
    SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

/// Native Windows Named Pipe client for Discord Local RPC IPC (\\.\pipe\discord-ipc-0..9).
class DiscordRpcClient {
public:
    ~DiscordRpcClient() { close(); }

    bool isConnected() const { return hPipe_ != INVALID_HANDLE_VALUE && authenticated_; }

    bool connectAndAuth(const std::string& clientId,
                        const std::string& clientSecret,
                        const std::string& providedAccessToken,
                        const std::string& refreshToken,
                        const std::string& workerUrl,
                        std::string& errOut) {
        close();
        if (clientId.empty() || (clientSecret.empty() && providedAccessToken.empty() && workerUrl.empty())) {
            errOut = "Connectez Discord via le bouton OAuth";
            return false;
        }

        // 1. Open \\.\pipe\discord-ipc-0..9
        for (int i = 0; i < 10; ++i) {
            std::wstring name = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(i);
            HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                hPipe_ = h;
                break;
            }
        }
        if (hPipe_ == INVALID_HANDLE_VALUE) {
            errOut = "Discord non lance";
            return false;
        }

        // 2. OP_HANDSHAKE (0)
        if (!writeFrame(0, json{{"v", 1}, {"client_id", clientId}})) {
            close(); errOut = "Handshake IPC echoue"; return false;
        }
        auto ready = readFrame();
        if (!ready || jsonStr(*ready, "evt") != "READY") {
            close(); errOut = "Discord READY non recu"; return false;
        }

        // 3. Try provided/cached OAuth2 access token first
        std::string token = !providedAccessToken.empty() ? providedAccessToken : loadCachedToken(clientId);
        if (!token.empty()) {
            auto authRes = sendCommand("AUTHENTICATE", {{"access_token", token}});
            if (authRes && jsonStr(*authRes, "evt") != "ERROR") {
                saveCachedToken(clientId, token);
                authenticated_ = true;
                return true;
            }
        }

        // 3b. Try automatic token refresh via Cloudflare OAuth Worker if refresh_token is available
        if (!refreshToken.empty() && !workerUrl.empty()) {
            std::string wBase = workerUrl;
            while (!wBase.empty() && wBase.back() == '/') wBase.pop_back();
            auto refRes = httpRequest("POST", wBase + "/discord/token",
                                      json{{"refresh_token", refreshToken}}.dump(), {}, 6000);
            if (refRes.ok) {
                try {
                    auto rj = json::parse(refRes.body);
                    token = jsonStr(rj, "access_token");
                    if (!token.empty()) {
                        auto authRes = sendCommand("AUTHENTICATE", {{"access_token", token}});
                        if (authRes && jsonStr(*authRes, "evt") != "ERROR") {
                            saveCachedToken(clientId, token);
                            authenticated_ = true;
                            return true;
                        }
                    }
                } catch (...) {}
            }
        }

        // 4. Request user authorization directly inside Discord desktop popup
        auto authz = sendCommand("AUTHORIZE", {
            {"client_id", clientId},
            {"scopes", json::array({"rpc", "rpc.voice.read", "rpc.voice.write"})}
        });
        if (!authz || jsonStr(*authz, "evt") == "ERROR" || !authz->contains("data") || !(*authz)["data"].is_object()) {
            close(); errOut = "Autorisation Discord refusee"; return false;
        }
        const std::string code = jsonStr((*authz)["data"], "code");
        if (code.empty()) {
            close(); errOut = "Code OAuth2 vide"; return false;
        }

        // 5. Exchange code via Cloudflare OAuth Worker (preferred) OR direct clientSecret fallback
        if (!workerUrl.empty() && clientSecret.empty()) {
            std::string wBase = workerUrl;
            while (!wBase.empty() && wBase.back() == '/') wBase.pop_back();
            auto tokRes = httpRequest("POST", wBase + "/discord/token", json{{"code", code}}.dump(), {}, 6000);
            if (!tokRes.ok) {
                close(); errOut = "Echange Worker OAuth echoue (" + tokRes.error + ")"; return false;
            }
            try {
                auto tj = json::parse(tokRes.body);
                token = jsonStr(tj, "access_token");
            } catch (...) {}
        } else {
            const std::string formBody =
                "client_id=" + urlEncode(clientId) +
                "&client_secret=" + urlEncode(clientSecret) +
                "&grant_type=authorization_code" +
                "&code=" + urlEncode(code) +
                "&redirect_uri=http%3A%2F%2F127.0.0.1";
            auto tokRes = httpRequest("POST", "https://discord.com/api/oauth2/token", formBody, {}, 6000, false,
                                      {{"Content-Type", "application/x-www-form-urlencoded"}});
            if (!tokRes.ok) {
                close(); errOut = "Echange OAuth2 echoue (" + tokRes.error + ")"; return false;
            }
            try {
                auto tj = json::parse(tokRes.body);
                token = jsonStr(tj, "access_token");
            } catch (...) {}
        }
        if (token.empty()) {
            close(); errOut = "Access token invalide"; return false;
        }

        // 6. AUTHENTICATE over IPC pipe
        auto authRes = sendCommand("AUTHENTICATE", {{"access_token", token}});
        if (!authRes || jsonStr(*authRes, "evt") == "ERROR") {
            close(); errOut = "Authentification RPC echouee"; return false;
        }
        saveCachedToken(clientId, token);
        authenticated_ = true;
        return true;
    }

    std::optional<json> sendCommand(const std::string& cmd, const json& args = json::object()) {
        if (hPipe_ == INVALID_HANDLE_VALUE) return std::nullopt;
        const std::string nonce = "osc-" + std::to_string(++nonceSeq_);
        json pkt = {{"cmd", cmd}, {"args", args}, {"nonce", nonce}};
        if (!writeFrame(1, pkt)) { close(); return std::nullopt; }
        for (int tries = 0; tries < 16; ++tries) {
            auto resp = readFrame();
            if (!resp) { close(); return std::nullopt; }
            if (jsonStr(*resp, "nonce") == nonce) return resp;
        }
        return std::nullopt;
    }

    void close() {
        if (hPipe_ != INVALID_HANDLE_VALUE) {
            CloseHandle(hPipe_);
            hPipe_ = INVALID_HANDLE_VALUE;
        }
        authenticated_ = false;
    }

private:
    bool writeFrame(uint32_t opcode, const json& payload) {
        std::string s = payload.dump();
        uint32_t hdr[2] = {opcode, static_cast<uint32_t>(s.size())};
        DWORD written = 0;
        if (!WriteFile(hPipe_, hdr, sizeof(hdr), &written, nullptr) || written != sizeof(hdr)) return false;
        if (!s.empty() && (!WriteFile(hPipe_, s.data(), static_cast<DWORD>(s.size()), &written, nullptr) || written != s.size())) return false;
        return true;
    }

    std::optional<json> readFrame() {
        uint32_t hdr[2]{};
        DWORD read = 0;
        if (!ReadFile(hPipe_, hdr, sizeof(hdr), &read, nullptr) || read != sizeof(hdr)) return std::nullopt;
        const uint32_t len = hdr[1];
        if (len > 1024 * 1024) return std::nullopt;
        std::string body(len, '\0');
        DWORD total = 0;
        while (total < len) {
            DWORD chunk = 0;
            if (!ReadFile(hPipe_, body.data() + total, len - total, &chunk, nullptr) || chunk == 0) return std::nullopt;
            total += chunk;
        }
        try { return json::parse(body); } catch (...) { return std::nullopt; }
    }

    HANDLE hPipe_ = INVALID_HANDLE_VALUE;
    bool authenticated_ = false;
    uint64_t nonceSeq_ = 0;
};

} // namespace

int main() {
    PluginApp app;
    std::mutex mtx;
    std::mutex rpcMtx;
    std::condition_variable cv;
    std::map<std::string, std::string> globalSettings;
    std::vector<TileBinding> tiles;
    bool stop = false;
    bool wake = false;
    bool muted = false;
    bool deafened = false;

    DiscordRpcClient rpc;

    auto pushStatusTiles = [&](bool m, bool d, bool rpcActive) {
        std::vector<TileBinding> local;
        { std::lock_guard<std::mutex> lk(mtx); local = tiles; }
        const char* val   = d ? "SOURDINE" : (m ? "MUET" : "ACTIF");
        const char* sub   = rpcActive ? "RPC Connecte" : (d ? "Micro + Casque" : (m ? "Micro coupe" : "Vocal ouvert"));
        const char* badge = d ? "DEAF" : (m ? "MUTE" : "ON");
        const char* acc   = (d || m) ? "#EF4444" : "#5865F2";
        for (const auto& t : local) {
            if (t.widgetId == "discord_status") {
                app.updateTile(t.tileUid, "DISCORD", val, sub, badge, acc, -1.0f);
            }
        }
    };

    std::thread worker([&]() {
        while (true) {
            std::vector<TileBinding> localTiles;
            std::map<std::string, std::string> localSettings;
            int intervalSec = 3;
            {
                std::unique_lock<std::mutex> lk(mtx);
                localTiles = tiles;
                localSettings = globalSettings;
                for (const auto& t : localTiles) {
                    try {
                        int v = std::stoi(getP(t.params, "refreshSec", "3"));
                        if (v >= 2) intervalSec = std::min(intervalSec, v);
                    } catch (...) {}
                }
            }

            const std::string cid = getP(localSettings, "clientId");
            const std::string sec = getP(localSettings, "clientSecret");
            const std::string tok = getP(localSettings, "accessToken");
            const std::string ref = getP(localSettings, "refreshToken");
            const std::string wrk = getP(localSettings, "oauthWorkerUrl");
            bool hasVoiceWidget = false;
            for (const auto& t : localTiles) {
                if (t.widgetId == "voice_members") hasVoiceWidget = true;
            }

            if (!cid.empty() && (!sec.empty() || !tok.empty() || !wrk.empty()) && (!localTiles.empty())) {
                std::lock_guard<std::mutex> rlk(rpcMtx);
                std::string err;
                if (!rpc.isConnected()) {
                    rpc.connectAndAuth(cid, sec, tok, ref, wrk, err);
                }
                if (rpc.isConnected()) {
                    if (auto vs = rpc.sendCommand("GET_VOICE_SETTINGS"); vs && vs->contains("data") && (*vs)["data"].is_object()) {
                        const bool m = jsonBool((*vs)["data"], "mute", false);
                        const bool d = jsonBool((*vs)["data"], "deaf", false);
                        { std::lock_guard<std::mutex> lk(mtx); muted = m; deafened = d; }
                        pushStatusTiles(m, d, true);
                    }
                    if (hasVoiceWidget) {
                        auto vc = rpc.sendCommand("GET_SELECTED_VOICE_CHANNEL");
                        std::string chName = "Aucun salon";
                        std::vector<std::string> lines;
                        std::string badge = "IDLE";
                        if (vc && vc->contains("data") && (*vc)["data"].is_object()) {
                            const auto& d = (*vc)["data"];
                            chName = jsonStr(d, "name", "Salon vocal");
                            if (d.contains("voice_states") && d["voice_states"].is_array()) {
                                badge = std::to_string(d["voice_states"].size());
                                for (const auto& st : d["voice_states"]) {
                                    std::string nick = jsonStr(st, "nick");
                                    if (nick.empty() && st.contains("user") && st["user"].is_object()) {
                                        nick = jsonStr(st["user"], "global_name");
                                        if (nick.empty()) nick = jsonStr(st["user"], "username", "Membre");
                                    }
                                    bool uMute = false;
                                    if (st.contains("voice_state") && st["voice_state"].is_object()) {
                                        uMute = jsonBool(st["voice_state"], "self_mute", false) || jsonBool(st["voice_state"], "mute", false);
                                    }
                                    lines.push_back(std::string(uMute ? "[M] " : "[+] ") + nick);
                                }
                            }
                        }
                        if (lines.empty()) lines.push_back("Non connecte en vocal");
                        for (const auto& t : localTiles) {
                            if (t.widgetId == "voice_members") {
                                app.updateTile(t.tileUid, chName, "", "", badge, "#5865F2", -1.0f, lines);
                            }
                        }
                    }
                } else if (hasVoiceWidget) {
                    for (const auto& t : localTiles) {
                        if (t.widgetId == "voice_members") {
                            app.updateTile(t.tileUid, "DISCORD RPC", "", "", "OFF", "#94A3B8", -1.0f, {err.empty() ? "En attente..." : err});
                        }
                    }
                }
            }

            std::unique_lock<std::mutex> lk(mtx);
            cv.wait_for(lk, std::chrono::seconds(intervalSec), [&]() { return stop || wake; });
            if (stop) break;
            wake = false;
        }
    });

    app.onConfig([&](const std::map<std::string, std::string>& settings, const std::vector<TileBinding>& nextTiles) {
        bool m = false, d = false;
        {
            std::lock_guard<std::mutex> lk(mtx);
            globalSettings = settings;
            tiles = nextTiles;
            m = muted; d = deafened;
            wake = true;
        }
        pushStatusTiles(m, d, rpc.isConnected());
        cv.notify_one();
    });

    app.onAction([&](const std::string& actionId, const std::string&, const std::map<std::string, std::string>& params) {
        const std::string cid = getP(params, "clientId");
        const std::string sec = getP(params, "clientSecret");
        const std::string tok = getP(params, "accessToken");
        const std::string ref = getP(params, "refreshToken");
        const std::string wrk = getP(params, "oauthWorkerUrl");

        if (actionId == "toggle_mute" || actionId == "toggle_deafen") {
            bool handledByRpc = false;
            if (!cid.empty() && (!sec.empty() || !tok.empty() || !wrk.empty())) {
                std::lock_guard<std::mutex> rlk(rpcMtx);
                std::string err;
                if (!rpc.isConnected()) rpc.connectAndAuth(cid, sec, tok, ref, wrk, err);
                if (rpc.isConnected()) {
                    bool curM = false, curD = false;
                    if (auto vs = rpc.sendCommand("GET_VOICE_SETTINGS"); vs && vs->contains("data") && (*vs)["data"].is_object()) {
                        curM = jsonBool((*vs)["data"], "mute", false);
                        curD = jsonBool((*vs)["data"], "deaf", false);
                    }
                    bool nextM = (actionId == "toggle_mute") ? !curM : curM;
                    bool nextD = (actionId == "toggle_deafen") ? !curD : curD;
                    if (actionId == "toggle_deafen" && nextD) nextM = true;
                    if (actionId == "toggle_mute" && !nextM) nextD = false;
                    auto res = rpc.sendCommand("SET_VOICE_SETTINGS", {{"mute", nextM}, {"deaf", nextD}});
                    if (res && jsonStr(*res, "evt") != "ERROR") {
                        { std::lock_guard<std::mutex> lk(mtx); muted = nextM; deafened = nextD; }
                        pushStatusTiles(nextM, nextD, true);
                        handledByRpc = true;
                    }
                }
            }
            if (!handledByRpc) {
                sendHotkeyCombo(getP(params, "hotkey", actionId == "toggle_mute" ? "Ctrl+Shift+M" : "Ctrl+Shift+D"));
                bool nextM = false, nextD = false;
                {
                    std::lock_guard<std::mutex> lk(mtx);
                    if (actionId == "toggle_mute") {
                        muted = !muted;
                        if (!muted) deafened = false;
                    } else {
                        deafened = !deafened;
                        if (deafened) muted = true;
                    }
                    nextM = muted; nextD = deafened;
                }
                pushStatusTiles(nextM, nextD, false);
            }
        } else if (actionId == "send_webhook") {
            const std::string url  = getP(params, "webhookUrl");
            const std::string user = getP(params, "username", "OpenStream Control");
            const std::string msg  = getP(params, "message", "Le live vient de demarrer !");
            if (url.empty()) return;
            json body = {{"username", user}, {"content", msg}};
            auto res = httpRequest("POST", url, body.dump(), {}, 6000);
            if (!res.ok) app.log("error", "Discord Webhook echoue: " + res.error);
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
