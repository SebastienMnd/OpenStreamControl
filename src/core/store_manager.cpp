#include "osc/store_manager.hpp"
#include "osc/updater.hpp"

#include <nlohmann/json.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#endif

#include <fstream>
#include <sstream>

namespace osc {
namespace {

using json = nlohmann::json;

#ifdef _WIN32
std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

bool httpGetText(std::string_view url, std::string& outBody, std::string& errOut) {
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
        errOut = "URL invalide";
        return false;
    }

    HINTERNET hSess = WinHttpOpen(L"OpenStreamControl-Store/1.0",
                                  WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) { errOut = "WinHttpOpen echoue"; return false; }
    WinHttpSetTimeouts(hSess, 4000, 4000, 4000, 4000);

    HINTERNET hConn = WinHttpConnect(hSess, host, uc.nPort, 0);
    HINTERNET hReq = hConn ? WinHttpOpenRequest(hConn, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                                WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    bool ok = false;
    if (hReq && WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD code = 0, sz = sizeof(code);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
        if (code == 200) {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                std::string chunk(avail, '\0');
                DWORD read = 0;
                if (WinHttpReadData(hReq, chunk.data(), avail, &read) && read > 0) {
                    outBody.append(chunk.data(), read);
                } else break;
            }
            ok = true;
        } else {
            errOut = "HTTP " + std::to_string(code);
        }
    } else {
        errOut = "Reseau indisponible";
    }
    if (hReq) WinHttpCloseHandle(hReq);
    if (hConn) WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);
    return ok;
}
#endif

std::string readFileText(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

} // namespace

std::string StoreManager::fetchCatalogJson(std::string_view remoteUrl,
                                           const std::filesystem::path& localFallbackFile,
                                           bool* usedFallbackOut,
                                           std::string* errorOut) {
    if (usedFallbackOut) *usedFallbackOut = false;
#ifdef _WIN32
    std::string body, err;
    if (httpGetText(remoteUrl, body, err)) {
        try {
            (void)json::parse(body);
            return body;
        } catch (...) {
            err = "Catalogue distant JSON invalide";
        }
    }
    if (errorOut) *errorOut = err;
#endif
    std::string local = readFileText(localFallbackFile);
    if (!local.empty()) {
        if (usedFallbackOut) *usedFallbackOut = true;
        return local;
    }
    return "{}";
}

bool StoreManager::installPluginArchive(std::string_view downloadUrl,
                                        std::string_view expectedSha256,
                                        std::string_view pluginId,
                                        const std::filesystem::path& pluginsDir,
                                        const std::filesystem::path& tempDir,
                                        std::string* errorOut) {
    if (downloadUrl.empty() || pluginId.empty()) {
        if (errorOut) *errorOut = "URL ou identifiant de plugin manquant";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(tempDir, ec);
    const auto zipPath = tempDir / (std::string(pluginId) + ".zip");
    std::string err;
    if (!Updater::downloadAndVerify(downloadUrl, zipPath, expectedSha256, &err)) {
        if (errorOut) *errorOut = err;
        return false;
    }

    const auto targetDir = pluginsDir / std::string(pluginId);
    std::filesystem::create_directories(targetDir, ec);

#ifdef _WIN32
    std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '"
                     + zipPath.wstring() + L"' -DestinationPath '" + targetDir.wstring() + L"' -Force\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mut(cmd.begin(), cmd.end());
    mut.push_back(L'\0');
    if (!CreateProcessW(nullptr, mut.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        if (errorOut) *errorOut = "Echec extraction archive ZIP";
        return false;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    std::filesystem::remove(zipPath, ec);
    if (exitCode != 0) {
        if (errorOut) *errorOut = "Erreur lors de l'extraction ZIP";
        return false;
    }
    return true;
#else
    std::string cmd = "unzip -qo \"" + zipPath.string() + "\" -d \"" + targetDir.string() + "\"";
    const int rc = std::system(cmd.c_str());
    std::filesystem::remove(zipPath, ec);
    if (rc != 0) {
        if (errorOut) *errorOut = "Erreur lors de l'extraction ZIP (unzip requis)";
        return false;
    }
    return true;
#endif
}

bool StoreManager::installThemeJson(std::string_view themeId,
                                    std::string_view themeJson,
                                    const std::filesystem::path& themesDir,
                                    std::string* errorOut) {
    if (themeId.empty() || themeJson.empty()) {
        if (errorOut) *errorOut = "Theme invalide";
        return false;
    }
    try {
        auto j = json::parse(themeJson);
        std::error_code ec;
        std::filesystem::create_directories(themesDir, ec);
        std::ofstream ofs(themesDir / (std::string(themeId) + ".json"), std::ios::binary | std::ios::trunc);
        ofs << j.dump(2);
        return ofs.good();
    } catch (const std::exception& e) {
        if (errorOut) *errorOut = e.what();
        return false;
    }
}

std::string StoreManager::listInstalledThemesJson(const std::filesystem::path& themesDir) {
    json arr = json::array();
    std::error_code ec;
    if (std::filesystem::exists(themesDir, ec) && std::filesystem::is_directory(themesDir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(themesDir, ec)) {
            if (entry.path().extension() != ".json") continue;
            try {
                std::ifstream ifs(entry.path(), std::ios::binary);
                json j;
                ifs >> j;
                if (j.is_object() && j.contains("id")) arr.push_back(std::move(j));
            } catch (...) {}
        }
    }
    return arr.dump();
}

} // namespace osc
