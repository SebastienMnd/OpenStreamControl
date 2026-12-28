#include "osc/plugin_manager.hpp"

#include <nlohmann/json.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#endif

#include <algorithm>
#include <chrono>
#include <fstream>
#include <set>

namespace osc {
namespace {

using json = nlohmann::json;

uint64_t nowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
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

std::wstring quoteArg(const std::wstring& arg) {
    if (arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (wchar_t c : arg) {
        if (c == L'"') out += L"\\\"";
        else out += c;
    }
    out += L"\"";
    return out;
}
#endif

PluginFieldSchema parseField(const json& jf) {
    PluginFieldSchema f;
    f.key          = jf.value("key", "");
    f.label        = jf.value("label", f.key);
    f.type         = jf.value("type", "text");
    f.defaultValue = jf.value("default", "");
    f.placeholder  = jf.value("placeholder", "");
    if (jf.contains("options") && jf["options"].is_array()) {
        for (const auto& opt : jf["options"]) {
            if (opt.is_string()) f.options.push_back(opt.get<std::string>());
        }
    }
    return f;
}

json buildInitNotification(const PluginManifest& m,
                           const std::map<std::string, std::string>& settings,
                           const std::vector<PluginTileBinding>& bindings) {
    json jBindings = json::array();
    for (const auto& b : bindings) {
        jBindings.push_back({
            {"tileUid", b.tileUid},
            {"widgetId", b.widgetId},
            {"width", b.width},
            {"height", b.height},
            {"params", b.params}
        });
    }
    return json{
        {"jsonrpc", "2.0"},
        {"method", "osc.init"},
        {"params", {
            {"pluginId", m.id},
            {"hostVersion", "0.4.0"},
            {"settings", settings},
            {"tiles", jBindings}
        }}
    };
}

} // namespace

bool parsePluginQualifiedId(std::string_view fullId,
                            std::string& outPluginId,
                            std::string& outMemberId) {
    constexpr std::string_view kPrefix = "plugin:";
    if (!fullId.starts_with(kPrefix)) return false;
    auto rest = fullId.substr(kPrefix.size());
    auto colon = rest.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= rest.size()) {
        return false;
    }
    outPluginId = std::string(rest.substr(0, colon));
    outMemberId = std::string(rest.substr(colon + 1));
    return true;
}

std::optional<PluginManifest> parsePluginManifest(const std::filesystem::path& manifestPath,
                                                  std::string* errorOut) {
    std::ifstream ifs(manifestPath, std::ios::binary);
    if (!ifs.is_open()) {
        if (errorOut) *errorOut = "Impossible d'ouvrir " + manifestPath.string();
        return std::nullopt;
    }
    json j;
    try {
        ifs >> j;
    } catch (const std::exception& e) {
        if (errorOut) *errorOut = std::string("JSON manifest invalide: ") + e.what();
        return std::nullopt;
    }

    PluginManifest m;
    m.id          = j.value("id", "");
    m.name        = j.value("name", "");
    m.version     = j.value("version", "1.0.0");
    m.author      = j.value("author", "Community");
    m.description = j.value("description", "");
    m.icon        = j.value("icon", "PU");
    m.runtime     = j.value("runtime", "native");
    m.entry       = j.value("entry", "");
    m.directory   = manifestPath.parent_path();
    if (j.contains("oauth") && j["oauth"].is_object()) {
        m.oauthProvider = j["oauth"].value("provider", "");
        m.oauthLabel    = j["oauth"].value("label", "");
    }

    if (m.id.empty() || m.name.empty() || m.entry.empty()) {
        if (errorOut) *errorOut = "Manifest incomplet (id, name et entry sont requis)";
        return std::nullopt;
    }

    if (j.contains("settings") && j["settings"].is_array()) {
        for (const auto& jf : j["settings"]) {
            if (jf.is_object()) {
                auto f = parseField(jf);
                if (!f.key.empty()) m.settingsSchema.push_back(std::move(f));
            }
        }
    }

    if (j.contains("actions") && j["actions"].is_array()) {
        for (const auto& ja : j["actions"]) {
            if (!ja.is_object()) continue;
            PluginActionDecl a;
            a.id          = ja.value("id", "");
            a.name        = ja.value("name", a.id);
            a.description = ja.value("description", "");
            a.target      = ja.value("target", "button");
            if (a.id.empty()) continue;
            a.fullId = "plugin:" + m.id + ":" + a.id;
            if (ja.contains("requiresSettings") && ja["requiresSettings"].is_array()) {
                for (const auto& rs : ja["requiresSettings"]) {
                    if (rs.is_string() && !rs.get<std::string>().empty()) a.requiresSettings.push_back(rs.get<std::string>());
                }
            }
            if (ja.contains("params") && ja["params"].is_array()) {
                for (const auto& jf : ja["params"]) {
                    if (jf.is_object()) {
                        auto f = parseField(jf);
                        if (!f.key.empty()) a.params.push_back(std::move(f));
                    }
                }
            }
            m.actions.push_back(std::move(a));
        }
    }

    if (j.contains("widgets") && j["widgets"].is_array()) {
        for (const auto& jw : j["widgets"]) {
            if (!jw.is_object()) continue;
            PluginWidgetDecl w;
            w.id            = jw.value("id", "");
            w.name          = jw.value("name", w.id);
            w.description   = jw.value("description", "");
            w.minWidth      = std::clamp(jw.value("minWidth", 1), 1, 4);
            w.minHeight     = std::clamp(jw.value("minHeight", 1), 1, 3);
            w.defaultWidth  = std::clamp(jw.value("defaultWidth", w.minWidth), w.minWidth, 4);
            w.defaultHeight = std::clamp(jw.value("defaultHeight", w.minHeight), w.minHeight, 3);
            if (w.id.empty()) continue;
            w.fullId = "plugin:" + m.id + ":" + w.id;
            if (jw.contains("requiresSettings") && jw["requiresSettings"].is_array()) {
                for (const auto& rs : jw["requiresSettings"]) {
                    if (rs.is_string() && !rs.get<std::string>().empty()) w.requiresSettings.push_back(rs.get<std::string>());
                }
            }
            if (jw.contains("params") && jw["params"].is_array()) {
                for (const auto& jf : jw["params"]) {
                    if (jf.is_object()) {
                        auto f = parseField(jf);
                        if (!f.key.empty()) w.params.push_back(std::move(f));
                    }
                }
            }
            m.widgets.push_back(std::move(w));
        }
    }

    return m;
}

struct PluginManager::RunningPlugin {
#ifdef _WIN32
    HANDLE hProcess   = nullptr;
    HANDLE hJob       = nullptr;
    HANDLE hStdinWr   = nullptr;
    HANDLE hStdoutRd  = nullptr;
#else
    pid_t childPid    = -1;
    int fdStdinWr     = -1;
    int fdStdoutRd    = -1;
#endif
    uint32_t pid = 0;
    std::atomic<bool> alive{false};
    std::atomic<uint64_t> messagesRx{0};
    std::atomic<uint64_t> messagesTx{0};
    std::mutex writeMtx;
    std::thread readerThread;

    ~RunningPlugin() {
        closeHandles();
        if (readerThread.joinable()) {
            readerThread.join();
        }
    }

    void closeHandles() {
#ifdef _WIN32
        if (hStdinWr)  { CloseHandle(hStdinWr);  hStdinWr = nullptr; }
        if (hStdoutRd) { CloseHandle(hStdoutRd); hStdoutRd = nullptr; }
        if (hProcess)  { CloseHandle(hProcess);  hProcess = nullptr; }
        if (hJob)      { CloseHandle(hJob);      hJob = nullptr; }
#else
        if (fdStdinWr >= 0)  { ::close(fdStdinWr);  fdStdinWr = -1; }
        if (fdStdoutRd >= 0) { ::close(fdStdoutRd); fdStdoutRd = -1; }
#endif
    }
};

PluginManager::PluginManager() = default;

PluginManager::~PluginManager() {
    stopAll();
}

void PluginManager::configure(std::vector<std::filesystem::path> searchDirs,
                              std::filesystem::path stateFile) {
    std::lock_guard<std::mutex> lock(mtx_);
    searchDirs_ = std::move(searchDirs);
    stateFile_  = std::move(stateFile);
    loadStateFileLocked();
}

void PluginManager::setTileUpdateCallback(TileUpdateCallback cb) {
    std::lock_guard<std::mutex> lock(mtx_);
    tileCb_ = std::move(cb);
}

void PluginManager::setLogCallback(LogCallback cb) {
    std::lock_guard<std::mutex> lock(mtx_);
    logCb_ = std::move(cb);
}

void PluginManager::discoverPlugins() {
    std::lock_guard<std::mutex> lock(mtx_);
    manifests_.clear();

    for (const auto& dir : searchDirs_) {
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
            continue;
        }
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_directory(ec)) continue;
            auto manifestPath = entry.path() / "manifest.json";
            if (!std::filesystem::exists(manifestPath, ec)) continue;
            std::string err;
            auto parsed = parsePluginManifest(manifestPath, &err);
            if (parsed) {
                const std::string id = parsed->id;
                if (enabledMap_.find(id) == enabledMap_.end()) {
                    enabledMap_[id] = true;
                }
                // Populate default settings for missing keys
                auto& s = settingsMap_[id];
                for (const auto& field : parsed->settingsSchema) {
                    if (s.find(field.key) == s.end()) {
                        s[field.key] = field.defaultValue;
                    }
                }
                manifests_[id] = std::move(*parsed);
            }
        }
    }
}

void PluginManager::syncActiveUsage(const std::vector<std::pair<std::string, PluginTileBinding>>& tileBindings,
                                    const std::vector<std::string>& referencedPluginIds) {
    std::lock_guard<std::mutex> lock(mtx_);

    std::map<std::string, std::vector<PluginTileBinding>> nextBindings;
    std::set<std::string> neededPlugins;

    for (const auto& [pluginId, binding] : tileBindings) {
        nextBindings[pluginId].push_back(binding);
        neededPlugins.insert(pluginId);
    }
    for (const auto& pid : referencedPluginIds) {
        neededPlugins.insert(pid);
    }

    bindingsByPlugin_ = std::move(nextBindings);

    // Stop plugins that are no longer needed or disabled
    std::vector<std::string> toStop;
    for (const auto& [pid, proc] : running_) {
        bool enabled = enabledMap_.contains(pid) ? enabledMap_[pid] : true;
        if (!enabled || !neededPlugins.contains(pid) || !manifests_.contains(pid)) {
            toStop.push_back(pid);
        }
    }
    for (const auto& pid : toStop) {
        stopPluginLocked(pid);
    }

    // Start or update plugins that are needed and enabled
    for (const auto& pid : neededPlugins) {
        if (!manifests_.contains(pid)) continue;
        bool enabled = enabledMap_.contains(pid) ? enabledMap_[pid] : true;
        if (!enabled) continue;

        auto it = running_.find(pid);
        if (it == running_.end() || !it->second->alive.load()) {
            startPluginLocked(pid);
        } else {
            // Notify running plugin of updated tile bindings/settings
            json j = {
                {"jsonrpc", "2.0"},
                {"method", "osc.config.changed"},
                {"params", {
                    {"settings", settingsMap_[pid]},
                    {"tiles", json::array()}
                }}
            };
            for (const auto& b : bindingsByPlugin_[pid]) {
                j["params"]["tiles"].push_back({
                    {"tileUid", b.tileUid},
                    {"widgetId", b.widgetId},
                    {"width", b.width},
                    {"height", b.height},
                    {"params", b.params}
                });
            }
            sendJsonRpcLocked(*it->second, j.dump());
        }
    }
}

bool PluginManager::triggerButtonAction(std::string_view fullActionId,
                                        std::string_view gesture,
                                        const std::map<std::string, std::string>& params) {
    std::string pluginId, actionId;
    if (!parsePluginQualifiedId(fullActionId, pluginId, actionId)) return false;

    std::lock_guard<std::mutex> lock(mtx_);
    if (!manifests_.contains(pluginId)) return false;
    if (enabledMap_.contains(pluginId) && !enabledMap_[pluginId]) return false;

    auto it = running_.find(pluginId);
    if (it == running_.end() || !it->second->alive.load()) {
        if (!startPluginLocked(pluginId)) return false;
        it = running_.find(pluginId);
    }

    json msg = {
        {"jsonrpc", "2.0"},
        {"id", nextRpcId_.fetch_add(1)},
        {"method", "osc.action.trigger"},
        {"params", {
            {"actionId", actionId},
            {"gesture", std::string(gesture)},
            {"params", params},
            {"settings", settingsMap_[pluginId]}
        }}
    };
    return sendJsonRpcLocked(*it->second, msg.dump());
}

bool PluginManager::triggerEncoderEvent(std::string_view fullActionId,
                                        int delta,
                                        bool pressed,
                                        const std::map<std::string, std::string>& params) {
    std::string pluginId, actionId;
    if (!parsePluginQualifiedId(fullActionId, pluginId, actionId)) return false;

    std::lock_guard<std::mutex> lock(mtx_);
    if (!manifests_.contains(pluginId)) return false;
    if (enabledMap_.contains(pluginId) && !enabledMap_[pluginId]) return false;

    auto it = running_.find(pluginId);
    if (it == running_.end() || !it->second->alive.load()) {
        if (!startPluginLocked(pluginId)) return false;
        it = running_.find(pluginId);
    }

    json msg = {
        {"jsonrpc", "2.0"},
        {"id", nextRpcId_.fetch_add(1)},
        {"method", "osc.encoder.event"},
        {"params", {
            {"actionId", actionId},
            {"delta", delta},
            {"pressed", pressed},
            {"params", params},
            {"settings", settingsMap_[pluginId]}
        }}
    };
    return sendJsonRpcLocked(*it->second, msg.dump());
}

bool PluginManager::setPluginEnabled(std::string_view pluginId, bool enabled) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string id(pluginId);
    if (!manifests_.contains(id)) return false;
    enabledMap_[id] = enabled;
    if (!enabled) {
        stopPluginLocked(id);
    } else if (bindingsByPlugin_.contains(id) && !bindingsByPlugin_[id].empty()) {
        startPluginLocked(id);
    }
    saveStateFileLocked();
    return true;
}

bool PluginManager::setPluginSettings(std::string_view pluginId,
                                      const std::map<std::string, std::string>& settings) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::string id(pluginId);
    if (!manifests_.contains(id)) return false;
    settingsMap_[id] = settings;
    saveStateFileLocked();

    auto it = running_.find(id);
    if (it != running_.end() && it->second->alive.load()) {
        json j = {
            {"jsonrpc", "2.0"},
            {"method", "osc.config.changed"},
            {"params", {
                {"settings", settingsMap_[id]},
                {"tiles", json::array()}
            }}
        };
        if (bindingsByPlugin_.contains(id)) {
            for (const auto& b : bindingsByPlugin_[id]) {
                j["params"]["tiles"].push_back({
                    {"tileUid", b.tileUid},
                    {"widgetId", b.widgetId},
                    {"width", b.width},
                    {"height", b.height},
                    {"params", b.params}
                });
            }
        }
        sendJsonRpcLocked(*it->second, j.dump());
    }
    return true;
}

void PluginManager::stopAll() {
    std::vector<std::shared_ptr<RunningPlugin>> procs;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        for (auto& [pid, proc] : running_) {
            if (proc) {
                if (proc->alive.load()) {
                    json shutdownMsg = {{"jsonrpc", "2.0"}, {"method", "osc.shutdown"}, {"params", json::object()}};
                    sendJsonRpcLocked(*proc, shutdownMsg.dump());
                }
                proc->alive.store(false);
#ifdef _WIN32
                if (proc->hProcess) {
                    if (WaitForSingleObject(proc->hProcess, 150) == WAIT_TIMEOUT) {
                        TerminateProcess(proc->hProcess, 0);
                    }
                }
                if (proc->hStdinWr) { CloseHandle(proc->hStdinWr); proc->hStdinWr = nullptr; }
                if (proc->hStdoutRd) { CloseHandle(proc->hStdoutRd); proc->hStdoutRd = nullptr; }
#else
                if (proc->childPid > 0) {
                    ::kill(proc->childPid, SIGTERM);
                    ::waitpid(proc->childPid, nullptr, WNOHANG);
                }
                proc->closeHandles();
#endif
                procs.push_back(std::move(proc));
            }
        }
        running_.clear();
    }
    // Destroy RunningPlugin outside mutex so readerThread.join() cannot deadlock
    procs.clear();
}

std::vector<PluginRuntimeInfo> PluginManager::listPlugins() const {
    std::lock_guard<std::mutex> lock(mtx_);
    std::vector<PluginRuntimeInfo> out;
    out.reserve(manifests_.size());

    for (const auto& [id, m] : manifests_) {
        PluginRuntimeInfo info;
        info.manifest = m;
        info.enabled  = enabledMap_.contains(id) ? enabledMap_.at(id) : true;
        if (settingsMap_.contains(id)) info.settings = settingsMap_.at(id);
        if (lastErrors_.contains(id)) info.lastError = lastErrors_.at(id);

        auto rit = running_.find(id);
        if (rit != running_.end() && rit->second && rit->second->alive.load()) {
            info.running    = true;
            info.status     = "running";
            info.pid        = rit->second->pid;
            info.messagesRx = rit->second->messagesRx.load();
            info.messagesTx = rit->second->messagesTx.load();
        } else if (!info.enabled) {
            info.status = "disabled";
        } else if (!info.lastError.empty()) {
            info.status = "error";
        } else {
            info.status = "idle";
        }
        out.push_back(std::move(info));
    }
    return out;
}

std::map<std::string, PluginTileState> PluginManager::tileStatesSnapshot() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return tileStates_;
}

bool PluginManager::startPluginLocked(const std::string& pluginId) {
    auto mit = manifests_.find(pluginId);
    if (mit == manifests_.end()) return false;
    const auto& m = mit->second;

    stopPluginLocked(pluginId);
    lastErrors_.erase(pluginId);

#ifdef _WIN32
    std::filesystem::path entryPath = m.directory / m.entry;
    std::error_code ec;
    if (!std::filesystem::exists(entryPath, ec)) {
        lastErrors_[pluginId] = "Point d'entree introuvable: " + entryPath.string();
        return false;
    }

    std::wstring cmdLine;
    if (m.runtime == "python") {
        cmdLine = L"python -u " + quoteArg(entryPath.wstring());
    } else if (m.runtime == "node") {
        cmdLine = L"node " + quoteArg(entryPath.wstring());
    } else if (m.runtime == "powershell") {
        cmdLine = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File " + quoteArg(entryPath.wstring());
    } else {
        cmdLine = quoteArg(entryPath.wstring());
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hChildStdoutRd = nullptr, hChildStdoutWr = nullptr;
    HANDLE hChildStdinRd  = nullptr, hChildStdinWr  = nullptr;

    if (!CreatePipe(&hChildStdoutRd, &hChildStdoutWr, &sa, 0) ||
        !CreatePipe(&hChildStdinRd, &hChildStdinWr, &sa, 0)) {
        if (hChildStdoutRd) CloseHandle(hChildStdoutRd);
        if (hChildStdoutWr) CloseHandle(hChildStdoutWr);
        if (hChildStdinRd)  CloseHandle(hChildStdinRd);
        if (hChildStdinWr)  CloseHandle(hChildStdinWr);
        lastErrors_[pluginId] = "Echec CreatePipe";
        return false;
    }

    SetHandleInformation(hChildStdoutRd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hChildStdinWr,  HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput  = hChildStdinRd;
    si.hStdOutput = hChildStdoutWr;
    si.hStdError  = GetStdHandle(STD_ERROR_HANDLE);

    PROCESS_INFORMATION pi{};
    std::wstring workDir = m.directory.wstring();
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    BOOL ok = CreateProcessW(
        nullptr,
        mutableCmd.data(),
        nullptr, nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        workDir.c_str(),
        &si,
        &pi
    );

    CloseHandle(hChildStdoutWr);
    CloseHandle(hChildStdinRd);

    if (!ok) {
        DWORD errCode = GetLastError();
        CloseHandle(hChildStdoutRd);
        CloseHandle(hChildStdinWr);
        lastErrors_[pluginId] = "Impossible de demarrer (" + m.runtime + "), code Win32=" + std::to_string(errCode);
        return false;
    }

    CloseHandle(pi.hThread);

    auto proc = std::make_shared<RunningPlugin>();
    proc->hProcess  = pi.hProcess;
    proc->hStdinWr  = hChildStdinWr;
    proc->hStdoutRd = hChildStdoutRd;
    proc->pid       = pi.dwProcessId;
    proc->alive.store(true);

    // Attach to a Job Object so the child plugin is guaranteed to die if host crashes
    HANDLE hJob = CreateJobObjectW(nullptr, nullptr);
    if (hJob) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        AssignProcessToJobObject(hJob, pi.hProcess);
        proc->hJob = hJob;
    }

    running_[pluginId] = proc;

    // Send initial osc.init notification with settings & active tile bindings
    auto initMsg = buildInitNotification(m, settingsMap_[pluginId], bindingsByPlugin_[pluginId]);
    sendJsonRpcLocked(*proc, initMsg.dump());

    proc->readerThread = std::thread([this, pluginId, proc]() {
        readerLoop(pluginId, proc);
    });
    return true;
#else
    std::filesystem::path entryPath = m.directory / m.entry;
    std::error_code ec;
    if (!std::filesystem::exists(entryPath, ec)) {
        lastErrors_[pluginId] = "Point d'entree introuvable: " + entryPath.string();
        return false;
    }
    int inPipe[2]{-1, -1}, outPipe[2]{-1, -1};
    if (::pipe(inPipe) != 0 || ::pipe(outPipe) != 0) {
        lastErrors_[pluginId] = "Echec pipe() POSIX";
        return false;
    }
    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(inPipe[0]); ::close(inPipe[1]);
        ::close(outPipe[0]); ::close(outPipe[1]);
        lastErrors_[pluginId] = "Echec fork() POSIX";
        return false;
    }
    if (pid == 0) {
        ::dup2(inPipe[0], STDIN_FILENO);
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::close(inPipe[0]); ::close(inPipe[1]);
        ::close(outPipe[0]); ::close(outPipe[1]);
#ifdef __linux__
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
        ::chdir(m.directory.c_str());
        std::string entryStr = entryPath.string();
        if (m.runtime == "python") {
            char* argv[] = {const_cast<char*>("python3"), const_cast<char*>("-u"), entryStr.data(), nullptr};
            ::execvp("python3", argv);
        } else if (m.runtime == "node") {
            char* argv[] = {const_cast<char*>("node"), entryStr.data(), nullptr};
            ::execvp("node", argv);
        } else {
            char* argv[] = {entryStr.data(), nullptr};
            ::execvp(entryStr.c_str(), argv);
        }
        ::_exit(127);
    }
    ::close(inPipe[0]);
    ::close(outPipe[1]);

    auto proc = std::make_shared<RunningPlugin>();
    proc->childPid   = pid;
    proc->fdStdinWr  = inPipe[1];
    proc->fdStdoutRd = outPipe[0];
    proc->pid        = static_cast<uint32_t>(pid);
    proc->alive.store(true);
    running_[pluginId] = proc;

    auto initMsg = buildInitNotification(m, settingsMap_[pluginId], bindingsByPlugin_[pluginId]);
    sendJsonRpcLocked(*proc, initMsg.dump());

    proc->readerThread = std::thread([this, pluginId, proc]() {
        readerLoop(pluginId, proc);
    });
    return true;
#endif
}

void PluginManager::stopPluginLocked(const std::string& pluginId) {
    auto it = running_.find(pluginId);
    if (it == running_.end()) return;
    auto proc = std::move(it->second);
    running_.erase(it);
    if (!proc) return;

    if (proc->alive.load()) {
        json shutdownMsg = {{"jsonrpc", "2.0"}, {"method", "osc.shutdown"}, {"params", json::object()}};
        sendJsonRpcLocked(*proc, shutdownMsg.dump());
    }
    proc->alive.store(false);
#ifdef _WIN32
    if (proc->hProcess) {
        if (WaitForSingleObject(proc->hProcess, 100) == WAIT_TIMEOUT) {
            TerminateProcess(proc->hProcess, 0);
        }
    }
    if (proc->hStdinWr)  { CloseHandle(proc->hStdinWr);  proc->hStdinWr = nullptr; }
    if (proc->hStdoutRd) { CloseHandle(proc->hStdoutRd); proc->hStdoutRd = nullptr; }
#else
    if (proc->childPid > 0) {
        ::kill(proc->childPid, SIGTERM);
        ::waitpid(proc->childPid, nullptr, WNOHANG);
    }
    proc->closeHandles();
#endif
    // Detach reader thread if called under lock to avoid deadlock on handlePluginMessage
    if (proc->readerThread.joinable()) {
        proc->readerThread.detach();
    }
}

bool PluginManager::sendJsonRpcLocked(RunningPlugin& proc, const std::string& jsonLine) {
#ifdef _WIN32
    std::lock_guard<std::mutex> wlock(proc.writeMtx);
    if (!proc.hStdinWr || !proc.alive.load()) return false;
    std::string framed = jsonLine + "\n";
    DWORD written = 0;
    BOOL ok = WriteFile(proc.hStdinWr, framed.data(), static_cast<DWORD>(framed.size()), &written, nullptr);
    if (ok && written == framed.size()) {
        proc.messagesTx.fetch_add(1);
        return true;
    }
    return false;
#else
    std::lock_guard<std::mutex> wlock(proc.writeMtx);
    if (proc.fdStdinWr < 0 || !proc.alive.load()) return false;
    std::string framed = jsonLine + "\n";
    ssize_t w = ::write(proc.fdStdinWr, framed.data(), framed.size());
    if (w == static_cast<ssize_t>(framed.size())) {
        proc.messagesTx.fetch_add(1);
        return true;
    }
    return false;
#endif
}

void PluginManager::readerLoop(const std::string& pluginId, std::shared_ptr<RunningPlugin> proc) {
#ifdef _WIN32
    std::string buffer;
    buffer.reserve(4096);
    char chunk[2048];

    while (proc->alive.load()) {
        DWORD bytesRead = 0;
        HANDLE hRd = proc->hStdoutRd;
        if (!hRd) break;
        BOOL ok = ReadFile(hRd, chunk, sizeof(chunk), &bytesRead, nullptr);
        if (!ok || bytesRead == 0) {
            break;
        }
        buffer.append(chunk, bytesRead);
        size_t pos = 0;
        while ((pos = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            buffer.erase(0, pos + 1);
            if (!line.empty()) {
                proc->messagesRx.fetch_add(1);
                handlePluginMessage(pluginId, line);
            }
        }
    }
    proc->alive.store(false);
#else
    std::string buffer;
    buffer.reserve(4096);
    char chunk[2048];
    while (proc->alive.load()) {
        int fd = proc->fdStdoutRd;
        if (fd < 0) break;
        ssize_t n = ::read(fd, chunk, sizeof(chunk));
        if (n <= 0) break;
        buffer.append(chunk, static_cast<size_t>(n));
        size_t pos = 0;
        while ((pos = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            buffer.erase(0, pos + 1);
            if (!line.empty()) {
                proc->messagesRx.fetch_add(1);
                handlePluginMessage(pluginId, line);
            }
        }
    }
    proc->alive.store(false);
#endif
}

void PluginManager::handlePluginMessage(const std::string& pluginId, const std::string& line) {
    json msg;
    try {
        msg = json::parse(line);
    } catch (...) {
        return;
    }
    if (!msg.is_object()) return;

    const std::string method = msg.value("method", "");
    const json params = msg.contains("params") && msg["params"].is_object() ? msg["params"] : json::object();

    if (method == "osc.tile.update") {
        const std::string tileUid = params.value("tileUid", "");
        if (tileUid.empty()) return;

        PluginTileState st;
        st.title       = params.value("title", "");
        st.value       = params.value("value", "");
        st.subtitle    = params.value("subtitle", "");
        st.badge       = params.value("badge", "");
        st.accentHex   = params.value("accent", "");
        st.progress    = params.value("progress", -1.0f);
        if (params.contains("lines") && params["lines"].is_array()) {
            for (const auto& ln : params["lines"]) {
                if (ln.is_string()) st.lines.push_back(ln.get<std::string>());
            }
        }
        st.updatedAtMs = nowMs();

        TileUpdateCallback cb;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            tileStates_[tileUid] = st;
            cb = tileCb_;
        }
        if (cb) cb(tileUid, st);
    } else if (method == "osc.log") {
        const std::string level = params.value("level", "info");
        const std::string text  = params.value("message", "");
        LogCallback cb;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (level == "error" && !text.empty()) {
                lastErrors_[pluginId] = text;
            }
            cb = logCb_;
        }
        if (cb) cb(pluginId, level, text);
    }
}

void PluginManager::loadStateFileLocked() {
    if (stateFile_.empty()) return;
    std::ifstream ifs(stateFile_, std::ios::binary);
    if (!ifs.is_open()) return;
    try {
        json j;
        ifs >> j;
        if (j.contains("enabled") && j["enabled"].is_object()) {
            for (auto& [k, v] : j["enabled"].items()) {
                if (v.is_boolean()) enabledMap_[k] = v.get<bool>();
            }
        }
        if (j.contains("settings") && j["settings"].is_object()) {
            for (auto& [pid, sobj] : j["settings"].items()) {
                if (!sobj.is_object()) continue;
                for (auto& [sk, sv] : sobj.items()) {
                    if (sv.is_string()) settingsMap_[pid][sk] = sv.get<std::string>();
                }
            }
        }
    } catch (...) {
    }
}

void PluginManager::saveStateFileLocked() const {
    if (stateFile_.empty()) return;
    try {
        std::error_code ec;
        std::filesystem::create_directories(stateFile_.parent_path(), ec);
        json j;
        j["enabled"]  = enabledMap_;
        j["settings"] = settingsMap_;
        auto tmp = stateFile_;
        tmp += ".tmp";
        {
            std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
            ofs << j.dump(2);
        }
        std::filesystem::rename(tmp, stateFile_, ec);
        if (ec) {
            std::filesystem::remove(stateFile_, ec);
            std::filesystem::rename(tmp, stateFile_, ec);
        }
    } catch (...) {
    }
}

} // namespace osc
