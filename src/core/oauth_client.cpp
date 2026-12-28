#include "osc/oauth_client.hpp"
#include "osc/updater.hpp"

#include <nlohmann/json.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace osc {
namespace {

using json = nlohmann::json;

std::string jsonStr(const json& j, const char* key) {
    if (!j.is_object()) return {};
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

std::string trimTrailingSlash(std::string_view s) {
    while (!s.empty() && s.back() == '/') s.remove_suffix(1);
    return std::string(s);
}

std::string randomHexState() {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint64_t> dis;
    const uint64_t a = dis(gen);
    const uint64_t b = dis(gen);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(32, '0');
    for (int i = 0; i < 16; ++i) {
        out[i]      = kHex[(a >> (60 - i * 4)) & 0xFu];
        out[16 + i] = kHex[(b >> (60 - i * 4)) & 0xFu];
    }
    return out;
}

std::string urlDecode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out.push_back(' ');
        } else if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hexVal(s[i + 1]);
            const int lo = hexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(s[i]);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::map<std::string, std::string> parseQueryParams(std::string_view reqLine) {
    std::map<std::string, std::string> out;
    const auto qPos = reqLine.find('?');
    if (qPos == std::string_view::npos) return out;
    auto endPos = reqLine.find(' ', qPos);
    std::string_view qs = (endPos == std::string_view::npos) ? reqLine.substr(qPos + 1) : reqLine.substr(qPos + 1, endPos - qPos - 1);
    while (!qs.empty()) {
        auto amp = qs.find('&');
        std::string_view pair = (amp == std::string_view::npos) ? qs : qs.substr(0, amp);
        auto eq = pair.find('=');
        if (eq != std::string_view::npos) {
            out[urlDecode(pair.substr(0, eq))] = urlDecode(pair.substr(eq + 1));
        }
        if (amp == std::string_view::npos) break;
        qs.remove_prefix(amp + 1);
    }
    return out;
}

#ifdef _WIN32
std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

bool winHttpJsonCall(const wchar_t* method,
                     std::string_view url,
                     std::string_view jsonBody,
                     std::string& outBody,
                     std::string& errOut) {
    std::wstring wUrl = utf8ToWide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc)) {
        errOut = "URL Worker OAuth invalide";
        return false;
    }

    HINTERNET hSess = WinHttpOpen(L"OpenStreamControl-OAuth/1.0",
                                  WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) { errOut = "WinHttpOpen echoue"; return false; }
    WinHttpSetTimeouts(hSess, 6000, 6000, 6000, 6000);

    HINTERNET hConn = WinHttpConnect(hSess, host, uc.nPort, 0);
    HINTERNET hReq = hConn ? WinHttpOpenRequest(hConn, method, path, nullptr, WINHTTP_NO_REFERER,
                                                WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    bool ok = false;
    if (hReq) {
        if (!jsonBody.empty()) {
            const wchar_t* hdr = L"Content-Type: application/json\r\n";
            WinHttpAddRequestHeaders(hReq, hdr, static_cast<DWORD>(wcslen(hdr)), WINHTTP_ADDREQ_FLAG_ADD);
        }
        if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               jsonBody.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(jsonBody.data()),
                               static_cast<DWORD>(jsonBody.size()), static_cast<DWORD>(jsonBody.size()), 0) &&
            WinHttpReceiveResponse(hReq, nullptr)) {
            DWORD code = 0, sz = sizeof(code);
            WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                std::string chunk(avail, '\0');
                DWORD read = 0;
                if (WinHttpReadData(hReq, chunk.data(), avail, &read) && read > 0) {
                    outBody.append(chunk.data(), read);
                } else break;
            }
            if (code >= 200 && code < 300) ok = true;
            else errOut = "Worker HTTP " + std::to_string(code);
        } else {
            errOut = "Worker OAuth inaccessible (verifiez son URL de deploiement)";
        }
    }
    if (hReq) WinHttpCloseHandle(hReq);
    if (hConn) WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);
    return ok;
}

bool writeDiscordFrame(HANDLE hPipe, uint32_t opcode, const json& payload) {
    const std::string s = payload.dump();
    uint32_t hdr[2] = {opcode, static_cast<uint32_t>(s.size())};
    DWORD written = 0;
    if (!WriteFile(hPipe, hdr, sizeof(hdr), &written, nullptr) || written != sizeof(hdr)) return false;
    if (!s.empty() && (!WriteFile(hPipe, s.data(), static_cast<DWORD>(s.size()), &written, nullptr) || written != s.size())) return false;
    return true;
}

bool readDiscordFrame(HANDLE hPipe, json& outJson) {
    uint32_t hdr[2]{};
    DWORD read = 0;
    if (!ReadFile(hPipe, hdr, sizeof(hdr), &read, nullptr) || read != sizeof(hdr)) return false;
    const uint32_t len = hdr[1];
    if (len > 1024 * 1024) return false;
    std::string body(len, '\0');
    DWORD total = 0;
    while (total < len) {
        DWORD chunk = 0;
        if (!ReadFile(hPipe, body.data() + total, len - total, &chunk, nullptr) || chunk == 0) return false;
        total += chunk;
    }
    try {
        outJson = json::parse(body);
        return true;
    } catch (...) {
        return false;
    }
}
#endif

} // namespace

OAuthResult OAuthClient::runBrowserFlow(std::string_view provider, std::string_view workerBaseUrl) {
    OAuthResult res;
    const std::string base = trimTrailingSlash(workerBaseUrl.empty() ? kDefaultOAuthWorkerUrl : workerBaseUrl);
    if (!base.starts_with("https://") && !base.starts_with("http://127.0.0.1") && !base.starts_with("http://localhost")) {
        res.error = "L'URL du Worker OAuth doit commencer par https://";
        return res;
    }

#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        res.error = "WSAStartup echoue";
        return res;
    }
    SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv == INVALID_SOCKET) {
        WSACleanup();
        res.error = "Impossible d'ouvrir un port local de retour OAuth";
        return res;
    }
    auto closeAll = [&](SOCKET client = INVALID_SOCKET) {
        if (client != INVALID_SOCKET) closesocket(client);
        closesocket(srv);
        WSACleanup();
    };
#else
    int srv = ::socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        res.error = "Impossible d'ouvrir un port local de retour OAuth";
        return res;
    }
    auto closeAll = [&](int client = -1) {
        if (client >= 0) ::close(client);
        ::close(srv);
    };
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0; // ephemeral free port

    if (bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(srv, 1) != 0) {
        closeAll();
        res.error = "Echec d'ecoute sur 127.0.0.1";
        return res;
    }

    socklen_t addrLen = sizeof(addr);
    if (getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &addrLen) != 0) {
        closeAll();
        res.error = "Impossible de lire le port local";
        return res;
    }
    const uint16_t port = ntohs(addr.sin_port);
    const std::string csrf = randomHexState();
    const std::string loginUrl = base + "/" + std::string(provider) + "/login?port=" + std::to_string(port) + "&state=" + csrf;

    if (!Updater::launchInstallerOrUrl(loginUrl)) {
        closeAll();
        res.error = "Impossible d'ouvrir le navigateur";
        return res;
    }

    // Wait up to 120 seconds for the browser redirect to http://127.0.0.1:<port>/callback
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(srv, &rfds);
    timeval tv{};
    tv.tv_sec = 120;
    tv.tv_usec = 0;
    const int sel = select(static_cast<int>(srv) + 1, &rfds, nullptr, nullptr, &tv);
    if (sel <= 0) {
        closeAll();
        res.error = "Delai d'authentification expire (120 s)";
        return res;
    }

    auto client = accept(srv, nullptr, nullptr);
#ifdef _WIN32
    if (client == INVALID_SOCKET) {
#else
    if (client < 0) {
#endif
        closeAll();
        res.error = "Connexion de retour OAuth interrompue";
        return res;
    }

    char buf[8192]{};
    const int n = recv(client, buf, sizeof(buf) - 1, 0);
    std::string req(n > 0 ? buf : "", n > 0 ? static_cast<size_t>(n) : 0);
    auto nl = req.find("\r\n");
    std::string firstLine = (nl != std::string::npos) ? req.substr(0, nl) : req;
    const auto qp = parseQueryParams(firstLine);

    const bool stateOk = (qp.contains("state") && qp.at("state") == csrf);
    const std::string errParam = qp.contains("error") ? qp.at("error") : "";
    const std::string accessToken = qp.contains("access_token") ? qp.at("access_token") : "";

    const bool success = stateOk && errParam.empty() && !accessToken.empty();
    const std::string html = success
        ? "<!DOCTYPE html><html lang='fr'><meta charset='utf-8'><title>OpenStreamControl</title>"
          "<body style='font-family:system-ui;background:#0b0d12;color:#eef1f7;display:grid;place-items:center;height:100vh;margin:0'>"
          "<div style='background:#131724;border:1px solid #10b981;border-radius:14px;padding:26px 32px;text-align:center'>"
          "<h2 style='margin:0 0 8px;color:#34d399'>✓ Connexion réussie !</h2>"
          "<p style='margin:0;color:#94a3b8;font-size:14px'>Vous pouvez fermer cet onglet et revenir dans OpenStreamControl.</p>"
          "</div></body></html>"
        : "<!DOCTYPE html><html lang='fr'><meta charset='utf-8'><title>OpenStreamControl</title>"
          "<body style='font-family:system-ui;background:#0b0d12;color:#eef1f7;display:grid;place-items:center;height:100vh;margin:0'>"
          "<div style='background:#131724;border:1px solid #ef4444;border-radius:14px;padding:26px 32px;text-align:center'>"
          "<h2 style='margin:0 0 8px;color:#f87171'>Authentification annulée ou échouée</h2>"
          "<p style='margin:0;color:#94a3b8;font-size:14px'>Vous pouvez fermer cet onglet et réessayer dans OpenStreamControl.</p>"
          "</div></body></html>";

    const std::string httpResp =
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\nContent-Length: " +
        std::to_string(html.size()) + "\r\n\r\n" + html;
    (void)send(client, httpResp.data(), static_cast<int>(httpResp.size()), 0);
    closeAll(client);

    if (!success) {
        res.error = !stateOk ? "Verification CSRF OAuth invalide" : (!errParam.empty() ? "Refuse par le service: " + errParam : "Jeton OAuth vide");
        return res;
    }

    res.ok = true;
    res.account = qp.contains("account") ? qp.at("account") : std::string(provider);
    res.settingsPatch["accessToken"] = accessToken;
    res.settingsPatch["oauthWorkerUrl"] = base;
    res.settingsPatch["oauthAccount"] = res.account;
    if (qp.contains("refresh_token") && !qp.at("refresh_token").empty()) {
        res.settingsPatch["refreshToken"] = qp.at("refresh_token");
    }
    if (provider == "twitch") {
        if (qp.contains("client_id") && !qp.at("client_id").empty())           res.settingsPatch["clientId"] = qp.at("client_id");
        if (qp.contains("broadcaster_id") && !qp.at("broadcaster_id").empty()) res.settingsPatch["broadcasterId"] = qp.at("broadcaster_id");
        if (qp.contains("channel") && !qp.at("channel").empty())               res.settingsPatch["channel"] = qp.at("channel");
    }
    return res;
}

OAuthResult OAuthClient::runDiscordIpcFlow(std::string_view workerBaseUrl) {
    OAuthResult res;
#ifndef _WIN32
    (void)workerBaseUrl;
    res.error = "Discord Local RPC IPC en 1 clic est disponible sur Windows";
    return res;
#else
    const std::string base = trimTrailingSlash(workerBaseUrl.empty() ? kDefaultOAuthWorkerUrl : workerBaseUrl);
    std::string cfgBody, err;
    if (!winHttpJsonCall(L"GET", base + "/discord/config", {}, cfgBody, err)) {
        res.error = "Impossible de joindre le Worker OAuth Discord: " + err;
        return res;
    }

    std::string clientId;
    try {
        auto cj = json::parse(cfgBody);
        clientId = cj.value("clientId", "");
    } catch (...) {}
    if (clientId.empty()) {
        res.error = "Le Worker OAuth n'a pas de DISCORD_CLIENT_ID configure";
        return res;
    }

    // 1. Connect to local Discord desktop app pipe (\\.\pipe\discord-ipc-0..9)
    HANDLE hPipe = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 10; ++i) {
        std::wstring name = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(i);
        HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            hPipe = h;
            break;
        }
    }
    if (hPipe == INVALID_HANDLE_VALUE) {
        res.error = "Application Discord non detectee. Ouvrez Discord sur votre PC puis reessayez.";
        return res;
    }

    // 2. Handshake + native Discord AUTHORIZE popup
    json frame;
    if (!writeDiscordFrame(hPipe, 0, json{{"v", 1}, {"client_id", clientId}}) ||
        !readDiscordFrame(hPipe, frame) || jsonStr(frame, "evt") != "READY") {
        CloseHandle(hPipe);
        res.error = "Handshake Discord IPC echoue";
        return res;
    }

    const std::string nonce = "osc-auth-" + randomHexState().substr(0, 8);
    const json authReq = {
        {"cmd", "AUTHORIZE"},
        {"args", {
            {"client_id", clientId},
            {"scopes", json::array({"rpc", "rpc.voice.read", "rpc.voice.write"})}
        }},
        {"nonce", nonce}
    };
    if (!writeDiscordFrame(hPipe, 1, authReq)) {
        CloseHandle(hPipe);
        res.error = "Envoi de la demande d'autorisation Discord echoue";
        return res;
    }

    std::string code;
    for (int tries = 0; tries < 16; ++tries) {
        json resp;
        if (!readDiscordFrame(hPipe, resp)) break;
        if (jsonStr(resp, "nonce") == nonce) {
            if (jsonStr(resp, "evt") == "ERROR") {
                CloseHandle(hPipe);
                res.error = "Autorisation refusee dans Discord";
                return res;
            }
            if (resp.contains("data") && resp["data"].is_object()) {
                code = jsonStr(resp["data"], "code");
            }
            break;
        }
    }
    CloseHandle(hPipe);

    if (code.empty()) {
        res.error = "Aucun code OAuth recu depuis Discord";
        return res;
    }

    // 3. Exchange code for access_token via Cloudflare Worker (Client Secret stays private!)
    std::string tokBody;
    if (!winHttpJsonCall(L"POST", base + "/discord/token", json{{"code", code}}.dump(), tokBody, err)) {
        res.error = "Echange du code Discord echoue: " + err;
        return res;
    }

    std::string accessToken, refreshToken;
    try {
        auto tj = json::parse(tokBody);
        accessToken = jsonStr(tj, "access_token");
        refreshToken = jsonStr(tj, "refresh_token");
    } catch (...) {}
    if (accessToken.empty()) {
        res.error = "Reponse Worker Discord invalide (access_token manquant)";
        return res;
    }

    res.ok = true;
    res.account = "Discord Desktop (RPC)";
    res.settingsPatch["clientId"] = clientId;
    res.settingsPatch["accessToken"] = accessToken;
    if (!refreshToken.empty()) res.settingsPatch["refreshToken"] = refreshToken;
    res.settingsPatch["oauthWorkerUrl"] = base;
    res.settingsPatch["oauthAccount"] = res.account;
    return res;
#endif
}

} // namespace osc
