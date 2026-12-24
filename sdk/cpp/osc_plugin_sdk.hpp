#pragma once

#include <nlohmann/json.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#endif

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace osc::sdk {

using json = nlohmann::json;

struct TileBinding {
    std::string tileUid;
    std::string widgetId;
    int width = 1;
    int height = 1;
    std::map<std::string, std::string> params;
};

struct HttpResponse {
    bool ok = false;
    int statusCode = 0;
    int latencyMs = 0;
    std::string body;
    std::string error;
};

#ifdef _WIN32
inline std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

inline std::string urlEncode(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

inline std::string base64Encode(const uint8_t* data, size_t len) {
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) v |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kTbl[(v >> 18) & 0x3F]);
        out.push_back(kTbl[(v >> 12) & 0x3F]);
        out.push_back(i + 1 < len ? kTbl[(v >> 6) & 0x3F] : '=');
        out.push_back(i + 2 < len ? kTbl[v & 0x3F] : '=');
    }
    return out;
}

inline std::string sha256Base64(std::string_view input) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    uint8_t digest[32]{};
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
            BCryptHashData(hHash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
                           static_cast<ULONG>(input.size()), 0);
            BCryptFinishHash(hHash, digest, sizeof(digest), 0);
            BCryptDestroyHash(hHash);
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    return base64Encode(digest, sizeof(digest));
}

/// Performs a synchronous HTTP/HTTPS request via native Windows WinHTTP (zero OpenSSL/curl dependencies).
inline HttpResponse httpRequest(std::string_view method,
                                std::string_view url,
                                std::string_view body = {},
                                std::string_view authHeader = {},
                                int timeoutMs = 6000,
                                bool allowInsecureTls = false,
                                const std::vector<std::pair<std::string, std::string>>& extraHeaders = {}) {
    HttpResponse res;
    const auto t0 = std::chrono::steady_clock::now();

    std::wstring wUrl = utf8ToWide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc)) {
        res.error = "URL invalide";
        return res;
    }

    HINTERNET hSession = WinHttpOpen(L"OpenStreamControl-Plugin/1.0",
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        res.error = "WinHttpOpen echoue";
        return res;
    }
    WinHttpSetTimeouts(hSession, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        res.error = "Connexion echouee";
        return res;
    }

    std::wstring wMethod = utf8ToWide(method.empty() ? "GET" : method);
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, wMethod.c_str(), pathBuf,
                                            nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        res.error = "OpenRequest echoue";
        return res;
    }

    if (allowInsecureTls && (uc.nScheme == INTERNET_SCHEME_HTTPS)) {
        DWORD secFlags = SECURITY_FLAG_IGNORE_UNKNOWN_CA |
                         SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                         SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                         SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_SECURITY_FLAGS, &secFlags, sizeof(secFlags));
    }

    std::wstring headers;
    if (!body.empty()) headers += L"Content-Type: application/json\r\n";
    if (!authHeader.empty()) headers += L"Authorization: " + utf8ToWide(authHeader) + L"\r\n";
    for (const auto& [hk, hv] : extraHeaders) {
        if (!hk.empty() && !hv.empty()) {
            headers += utf8ToWide(hk) + L": " + utf8ToWide(hv) + L"\r\n";
        }
    }

    BOOL sent = WinHttpSendRequest(
        hRequest,
        headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
        headers.empty() ? 0 : static_cast<DWORD>(headers.size()),
        body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
        static_cast<DWORD>(body.size()),
        static_cast<DWORD>(body.size()),
        0
    );

    if (sent && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
        res.statusCode = static_cast<int>(statusCode);

        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
            std::string chunk(avail, '\0');
            DWORD read = 0;
            if (WinHttpReadData(hRequest, chunk.data(), avail, &read) && read > 0) {
                res.body.append(chunk.data(), read);
            } else {
                break;
            }
        }
        res.ok = (res.statusCode >= 200 && res.statusCode < 300);
        if (!res.ok) res.error = "HTTP " + std::to_string(res.statusCode);
    } else {
        res.error = "Erreur reseau WinHTTP (" + std::to_string(GetLastError()) + ")";
    }

    res.latencyMs = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0
        ).count()
    );

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return res;
}
#endif

/// Lightweight JSON-RPC 2.0 stdio client for native C++20 OpenStream Control plugins.
class PluginApp {
public:
    using ConfigCallback  = std::function<void(const std::map<std::string, std::string>& settings,
                                               const std::vector<TileBinding>& tiles)>;
    using ActionCallback  = std::function<void(const std::string& actionId,
                                               const std::string& gesture,
                                               const std::map<std::string, std::string>& params)>;
    using EncoderCallback = std::function<void(const std::string& actionId,
                                               int delta,
                                               bool pressed,
                                               const std::map<std::string, std::string>& params)>;
    using ShutdownCallback = std::function<void()>;

    void onConfig(ConfigCallback cb)     { onConfig_   = std::move(cb); }
    void onAction(ActionCallback cb)     { onAction_   = std::move(cb); }
    void onEncoder(EncoderCallback cb)   { onEncoder_  = std::move(cb); }
    void onShutdown(ShutdownCallback cb) { onShutdown_ = std::move(cb); }

    void updateTile(std::string_view tileUid,
                    std::string_view title,
                    std::string_view value,
                    std::string_view subtitle = {},
                    std::string_view badge = {},
                    std::string_view accentHex = {},
                    float progress = -1.0f,
                    const std::vector<std::string>& lines = {}) {
        sendRpc("osc.tile.update", {
            {"tileUid", std::string(tileUid)},
            {"title", std::string(title)},
            {"value", std::string(value)},
            {"subtitle", std::string(subtitle)},
            {"badge", std::string(badge)},
            {"accent", std::string(accentHex)},
            {"progress", progress},
            {"lines", lines}
        });
    }

    void log(std::string_view level, std::string_view message) {
        sendRpc("osc.log", {
            {"level", std::string(level)},
            {"message", std::string(message)}
        });
    }

    void run() {
        std::ios::sync_with_stdio(false);
        std::string line;
        while (std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;

            json msg;
            try {
                msg = json::parse(line);
            } catch (...) {
                continue;
            }

            const std::string method = msg.value("method", "");
            const json params = msg.contains("params") && msg["params"].is_object()
                              ? msg["params"] : json::object();

            if (method == "osc.init" || method == "osc.config.changed") {
                std::map<std::string, std::string> settings;
                if (params.contains("settings") && params["settings"].is_object()) {
                    for (auto& [k, v] : params["settings"].items()) {
                        if (v.is_string()) settings[k] = v.get<std::string>();
                    }
                }
                std::vector<TileBinding> tiles;
                if (params.contains("tiles") && params["tiles"].is_array()) {
                    for (const auto& jt : params["tiles"]) {
                        if (!jt.is_object()) continue;
                        TileBinding b;
                        b.tileUid  = jt.value("tileUid", "");
                        b.widgetId = jt.value("widgetId", "");
                        b.width    = jt.value("width", 1);
                        b.height   = jt.value("height", 1);
                        if (jt.contains("params") && jt["params"].is_object()) {
                            for (auto& [pk, pv] : jt["params"].items()) {
                                if (pv.is_string()) b.params[pk] = pv.get<std::string>();
                            }
                        }
                        // Inherit global plugin settings as fallback for any unset tile parameter
                        for (const auto& [sk, sv] : settings) {
                            if (!b.params.contains(sk) || b.params[sk].empty()) {
                                b.params[sk] = sv;
                            }
                        }
                        if (!b.tileUid.empty()) tiles.push_back(std::move(b));
                    }
                }
                if (onConfig_) onConfig_(settings, tiles);
            } else if (method == "osc.action.trigger") {
                std::map<std::string, std::string> p;
                if (params.contains("params") && params["params"].is_object()) {
                    for (auto& [k, v] : params["params"].items()) {
                        if (v.is_string()) p[k] = v.get<std::string>();
                    }
                }
                if (onAction_) {
                    // Merge global settings as fallback under per-action params
                    if (params.contains("settings") && params["settings"].is_object()) {
                        for (auto& [sk, sv] : params["settings"].items()) {
                            if (sv.is_string() && (!p.contains(sk) || p[sk].empty())) {
                                p[sk] = sv.get<std::string>();
                            }
                        }
                    }
                    onAction_(params.value("actionId", ""), params.value("gesture", "short"), p);
                }
            } else if (method == "osc.encoder.event") {
                std::map<std::string, std::string> p;
                if (params.contains("params") && params["params"].is_object()) {
                    for (auto& [k, v] : params["params"].items()) {
                        if (v.is_string()) p[k] = v.get<std::string>();
                    }
                }
                if (params.contains("settings") && params["settings"].is_object()) {
                    for (auto& [sk, sv] : params["settings"].items()) {
                        if (sv.is_string() && (!p.contains(sk) || p[sk].empty())) {
                            p[sk] = sv.get<std::string>();
                        }
                    }
                }
                if (onEncoder_) {
                    onEncoder_(params.value("actionId", ""),
                               params.value("delta", 0),
                               params.value("pressed", false), p);
                }
            } else if (method == "osc.shutdown") {
                if (onShutdown_) onShutdown_();
                break;
            }
        }
        if (onShutdown_) onShutdown_();
    }

private:
    void sendRpc(std::string_view method, const json& params) {
        json msg = {
            {"jsonrpc", "2.0"},
            {"method", std::string(method)},
            {"params", params}
        };
        std::lock_guard<std::mutex> lock(outMtx_);
        std::cout << msg.dump() << "\n" << std::flush;
    }

    std::mutex outMtx_;
    ConfigCallback   onConfig_;
    ActionCallback   onAction_;
    EncoderCallback  onEncoder_;
    ShutdownCallback onShutdown_;
};

} // namespace osc::sdk
