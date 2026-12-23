#include "osc/updater.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
#endif

namespace osc {

namespace {

std::string toLowerCopy(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool isHex64(std::string_view s) {
    if (s.size() != 64) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

#ifdef _WIN32
std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

struct HttpResponse {
    bool ok = false;
    DWORD statusCode = 0;
    std::string body;
    std::string error;
};

HttpResponse winHttpGet(std::string_view urlUtf8, const std::filesystem::path* writeToFile = nullptr) {
    HttpResponse res;
    const std::wstring urlW = utf8ToWide(urlUtf8);
    if (urlW.empty()) { res.error = "URL vide"; return res; }

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));

    if (!WinHttpCrackUrl(urlW.c_str(), static_cast<DWORD>(urlW.size()), 0, &uc)) {
        res.error = "URL invalide";
        return res;
    }

    const std::wstring userAgent = L"OpenStreamControl/" + utf8ToWide(kAppVersionString);
    HINTERNET hSession = WinHttpOpen(userAgent.c_str(),
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { res.error = "WinHttpOpen a echoue"; return res; }

    WinHttpSetTimeouts(hSession, 5000, 6000, 10000, 20000);

    HINTERNET hConnect = WinHttpConnect(hSession, uc.lpszHostName, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        res.error = "Connexion au serveur impossible";
        return res;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", uc.lpszUrlPath,
                                            nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        res.error = "WinHttpOpenRequest a echoue";
        return res;
    }

    // Enable automatic redirects (needed for GitHub release asset downloads -> objects.githubusercontent.com)
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    const wchar_t* extraHeaders = L"Accept: application/vnd.github+json\r\n";
    if (!WinHttpSendRequest(hRequest, extraHeaders, static_cast<DWORD>(-1),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, nullptr)) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        res.error = "Impossible de joindre GitHub (hors ligne ou pare-feu)";
        return res;
    }

    DWORD status = 0;
    DWORD statusSz = sizeof(status);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX);
    res.statusCode = status;

    std::ofstream outFile;
    if (writeToFile && status >= 200 && status < 300) {
        std::error_code ec;
        std::filesystem::create_directories(writeToFile->parent_path(), ec);
        outFile.open(*writeToFile, std::ios::binary | std::ios::trunc);
        if (!outFile) {
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            res.error = "Impossible d'ecrire le fichier de mise a jour";
            return res;
        }
    }

    std::array<char, 16384> chunk{};
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) break;
        while (avail > 0) {
            const DWORD toRead = std::min<DWORD>(avail, static_cast<DWORD>(chunk.size()));
            DWORD read = 0;
            if (!WinHttpReadData(hRequest, chunk.data(), toRead, &read) || read == 0) break;
            if (writeToFile && outFile.is_open()) {
                outFile.write(chunk.data(), static_cast<std::streamsize>(read));
            } else {
                res.body.append(chunk.data(), read);
            }
            avail -= read;
        }
    }

    if (outFile.is_open()) outFile.close();
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    res.ok = (status >= 200 && status < 300);
    if (!res.ok) res.error = "HTTP " + std::to_string(status);
    return res;
}
#endif

} // namespace

std::string Updater::extractSha256ForAsset(std::string_view sumsText, std::string_view targetAssetName) {
    std::istringstream iss{std::string(sumsText)};
    std::string line;
    std::string firstValid;
    const std::string targetLower = toLowerCopy(targetAssetName);

    while (std::getline(iss, line)) {
        std::istringstream ls(line);
        std::string hashTok, fileTok;
        if (!(ls >> hashTok)) continue;
        if (!isHex64(hashTok)) continue;
        const std::string hashLower = toLowerCopy(hashTok);
        if (firstValid.empty()) firstValid = hashLower;
        if (ls >> fileTok) {
            // Strip optional leading '*' from sha256sum binary mode
            if (!fileTok.empty() && fileTok.front() == '*') fileTok.erase(fileTok.begin());
            if (!targetLower.empty() && toLowerCopy(fileTok) == targetLower) {
                return hashLower;
            }
        }
    }
    return firstValid;
}

UpdateCheckResult Updater::parseGitHubReleaseJson(std::string_view jsonText, const SemVer& current) {
    UpdateCheckResult out;
    out.currentVersion = current.toString();

    try {
        const auto j = nlohmann::json::parse(jsonText);
        const std::string tag = j.value("tag_name", "");
        const auto parsed = parseSemVer(tag);
        if (!parsed) {
            out.error = "Tag SemVer invalide: " + tag;
            return out;
        }

        out.ok = true;
        out.latestVersion = parsed->toString();
        out.updateAvailable = (*parsed > current);
        out.releaseUrl = j.value("html_url", "");
        out.releaseNotes = j.value("body", "");
        if (out.releaseNotes.size() > 600) {
            out.releaseNotes = out.releaseNotes.substr(0, 597) + "...";
        }

        std::string shaAssetUrl;
        if (j.contains("assets") && j["assets"].is_array()) {
            for (const auto& a : j["assets"]) {
                if (!a.is_object()) continue;
                const std::string name = a.value("name", "");
                const std::string low = toLowerCopy(name);
                const std::string dl = a.value("browser_download_url", "");
                if (dl.empty()) continue;

                if (low.ends_with(".exe")) {
                    // Prefer Setup installer if multiple .exe exist
                    if (out.downloadUrl.empty() || low.find("setup") != std::string::npos) {
                        out.downloadUrl = dl;
                        out.assetName = name;
                        out.assetSize = a.value("size", 0ull);
                    }
                } else if (low.find("sha256") != std::string::npos) {
                    shaAssetUrl = dl;
                }
            }
        }

#ifdef _WIN32
        if (!shaAssetUrl.empty() && out.updateAvailable && !out.assetName.empty()) {
            const auto shaRes = winHttpGet(shaAssetUrl);
            if (shaRes.ok) {
                out.expectedSha256 = extractSha256ForAsset(shaRes.body, out.assetName);
            }
        }
#else
        (void)shaAssetUrl;
#endif
    } catch (const std::exception& ex) {
        out.error = ex.what();
    }
    return out;
}

UpdateCheckResult Updater::checkLatestRelease(std::string_view githubRepo, const SemVer& current) {
    UpdateCheckResult out;
    out.currentVersion = current.toString();
#ifdef _WIN32
    const std::string apiUrl = "https://api.github.com/repos/" + std::string(githubRepo) + "/releases/latest";
    const auto res = winHttpGet(apiUrl);
    if (!res.ok) {
        if (res.statusCode == 404) {
            out.ok = true;
            out.noReleasePublished = true;
            out.latestVersion = out.currentVersion;
            out.releaseUrl = "https://github.com/" + std::string(githubRepo) + "/releases";
            return out;
        }
        out.error = res.error;
        return out;
    }
    return parseGitHubReleaseJson(res.body, current);
#else
    (void)githubRepo;
    out.error = "WinHTTP est uniquement supporte sur Windows";
    return out;
#endif
}

std::string Updater::computeFileSha256Hex(const std::filesystem::path& filePath, std::string* errorOut) {
#ifdef _WIN32
    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        if (errorOut) *errorOut = "Impossible d'ouvrir le fichier pour SHA-256";
        return {};
    }

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        if (errorOut) *errorOut = "BCryptOpenAlgorithmProvider a echoue";
        return {};
    }

    DWORD hashObjSize = 0, cbData = 0, hashLen = 0;
    BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hashObjSize), sizeof(DWORD), &cbData, 0);
    BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(DWORD), &cbData, 0);

    std::vector<UCHAR> hashObj(hashObjSize);
    std::vector<UCHAR> hashVal(hashLen);
    std::string hexOut;

    if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), hashObjSize, nullptr, 0, 0) == 0) {
        std::array<char, 16384> buf{};
        while (in.good()) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            const std::streamsize got = in.gcount();
            if (got > 0) {
                BCryptHashData(hHash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(got), 0);
            }
        }
        if (BCryptFinishHash(hHash, hashVal.data(), hashLen, 0) == 0) {
            hexOut.reserve(hashLen * 2);
            static constexpr char kHex[] = "0123456789abcdef";
            for (UCHAR b : hashVal) {
                hexOut.push_back(kHex[(b >> 4) & 0x0Fu]);
                hexOut.push_back(kHex[b & 0x0Fu]);
            }
        }
        BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return hexOut;
#else
    (void)filePath;
    if (errorOut) *errorOut = "BCrypt est uniquement supporte sur Windows";
    return {};
#endif
}

bool Updater::downloadAndVerify(std::string_view downloadUrl,
                                const std::filesystem::path& destPath,
                                std::string_view expectedSha256Hex,
                                std::string* errorOut) {
#ifdef _WIN32
    const auto res = winHttpGet(downloadUrl, &destPath);
    if (!res.ok) {
        if (errorOut) *errorOut = res.error;
        return false;
    }
    if (!expectedSha256Hex.empty()) {
        std::string hashErr;
        const std::string actual = computeFileSha256Hex(destPath, &hashErr);
        if (actual.empty() || toLowerCopy(actual) != toLowerCopy(expectedSha256Hex)) {
            std::error_code ec;
            std::filesystem::remove(destPath, ec);
            if (errorOut) {
                *errorOut = "Verification SHA-256 echouee (fichier corrompu ou modifie)";
            }
            return false;
        }
    }
    return true;
#else
    (void)downloadUrl; (void)destPath; (void)expectedSha256Hex;
    if (errorOut) *errorOut = "Non supporte hors Windows";
    return false;
#endif
}

bool Updater::launchInstallerOrUrl(std::string_view target) {
#ifdef _WIN32
    const std::wstring wTarget = utf8ToWide(target);
    if (wTarget.empty()) return false;
    HINSTANCE res = ShellExecuteW(nullptr, L"open", wTarget.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<intptr_t>(res) > 32;
#else
    (void)target;
    return false;
#endif
}

} // namespace osc
