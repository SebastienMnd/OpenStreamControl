#include "osc/ipc_bridge.hpp"
#include "osc/hercules_xml.hpp"
#include "osc/oauth_client.hpp"
#include "osc/store_manager.hpp"
#include "osc/updater.hpp"
#include "osc/version.hpp"

#include <nlohmann/json.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#pragma comment(lib, "comdlg32.lib")
#endif

#include <algorithm>
#include <array>
#include <thread>

namespace osc {

namespace {

using json = nlohmann::json;

json metersToJson(const std::vector<AudioSourceMeter>& meters,
                  std::unordered_set<std::string>* sentIconIds = nullptr,
                  bool forceIncludeIcons = false) {
    json arr = json::array();
    for (const auto& m : meters) {
        std::string iconOut;
        if (!m.iconDataUrl.empty()) {
            if (forceIncludeIcons || !sentIconIds) {
                iconOut = m.iconDataUrl;
                if (sentIconIds) sentIconIds->insert(m.id);
            } else if (sentIconIds->insert(m.id).second) {
                iconOut = m.iconDataUrl; // First time this app is seen -> send icon once!
            }
        }
        arr.push_back({
            {"id", m.id},
            {"displayName", m.displayName},
            {"isCapture", m.isCapture},
            {"isApp", m.isApp},
            {"peak", m.peak},
            {"volume", m.volume},
            {"muted", m.muted},
            {"processId", m.processId},
            {"routedChannel", m.routedChannel},
            {"iconDataUrl", iconOut}
        });
    }
    return arr;
}

json snapshotToJson(const EngineLiveSnapshot& snap,
                    std::unordered_set<std::string>* sentIconIds = nullptr,
                    bool forceIncludeIcons = false) {
    return json{
        {"hardwareConnected", snap.hardwareConnected},
        {"isCreatorMode", snap.isCreatorMode},
        {"isVolumeMuted", snap.isVolumeMuted},
        {"masterVolume", snap.masterVolume},
        {"activePage", snap.activePage},
        {"lcdBrightness", snap.lcdBrightness},
        {"lcdTheme", snap.lcdTheme},
        {"lineOutSource", snap.lineOutSource},
        {"lineOutMuted", snap.lineOutMuted},
        {"creatorMuted", snap.creatorMuted},
        {"audienceMuted", snap.audienceMuted},
        {"creatorVolumes", snap.creatorVolumes},
        {"creatorMutes", snap.creatorMutes},
        {"audienceVolumes", snap.audienceVolumes},
        {"audienceMutes", snap.audienceMutes},
        {"hardwareMeters", metersToJson(snap.hardwareMeters)},
        {"appSessions", metersToJson(snap.appSessions, sentIconIds, forceIncludeIcons)},
        {"micBands", snap.micBands},
        {"telemetry", {
            {"cpuPercent", snap.telemetry.cpuPercent},
            {"ramPercent", snap.telemetry.ramPercent},
            {"ramUsedGb", snap.telemetry.ramUsedGb},
            {"ramTotalGb", snap.telemetry.ramTotalGb},
            {"gpuPercent", snap.telemetry.gpuPercent},
            {"gpuTempC", snap.telemetry.gpuTempC},
            {"gpuAvailable", snap.telemetry.gpuAvailable},
            {"netDownKBps", snap.telemetry.netDownKBps},
            {"netUpKBps", snap.telemetry.netUpKBps},
            {"timeStr", snap.telemetry.timeStr},
            {"timeSecStr", snap.telemetry.timeSecStr},
            {"dateStr", snap.telemetry.dateStr}
        }},
        {"timerRunning", snap.timerRunning},
        {"timerElapsedMs", snap.timerElapsedMs},
        {"activeMicPresetId", snap.activeMicPresetId},
        {"activeMicPresetName", snap.activeMicPresetName},
        {"micGateEnabled", snap.micGateEnabled},
        {"micCompEnabled", snap.micCompEnabled},
        {"micLimiterEnabled", snap.micLimiterEnabled},
        {"media", {
            {"playing", snap.media.playing},
            {"title", snap.media.title},
            {"artist", snap.media.artist}
        }},
        {"pluginTiles", [&]() {
            json pt = json::object();
            for (const auto& [uid, st] : snap.pluginTiles) {
                pt[uid] = {
                    {"title", st.title},
                    {"value", st.value},
                    {"subtitle", st.subtitle},
                    {"badge", st.badge},
                    {"accent", st.accentHex},
                    {"progress", st.progress},
                    {"lines", st.lines}
                };
            }
            return pt;
        }()}
    };
}

json fieldSchemaToJson(const PluginFieldSchema& f) {
    return json{
        {"key", f.key},
        {"label", f.label},
        {"type", f.type},
        {"default", f.defaultValue},
        {"placeholder", f.placeholder},
        {"options", f.options}
    };
}

json pluginsToJson(const std::vector<PluginRuntimeInfo>& plugins) {
    json arr = json::array();
    for (const auto& p : plugins) {
        json jSettings = json::array();
        for (const auto& f : p.manifest.settingsSchema) jSettings.push_back(fieldSchemaToJson(f));

        json jActions = json::array();
        for (const auto& a : p.manifest.actions) {
            json jP = json::array();
            for (const auto& f : a.params) jP.push_back(fieldSchemaToJson(f));
            jActions.push_back({
                {"id", a.id},
                {"fullId", a.fullId},
                {"name", a.name},
                {"description", a.description},
                {"target", a.target},
                {"requiresSettings", a.requiresSettings},
                {"params", jP}
            });
        }

        json jWidgets = json::array();
        for (const auto& w : p.manifest.widgets) {
            json jP = json::array();
            for (const auto& f : w.params) jP.push_back(fieldSchemaToJson(f));
            jWidgets.push_back({
                {"id", w.id},
                {"fullId", w.fullId},
                {"name", w.name},
                {"description", w.description},
                {"defaultWidth", w.defaultWidth},
                {"defaultHeight", w.defaultHeight},
                {"minWidth", w.minWidth},
                {"minHeight", w.minHeight},
                {"requiresSettings", w.requiresSettings},
                {"params", jP}
            });
        }

        arr.push_back({
            {"id", p.manifest.id},
            {"name", p.manifest.name},
            {"version", p.manifest.version},
            {"author", p.manifest.author},
            {"description", p.manifest.description},
            {"icon", p.manifest.icon},
            {"runtime", p.manifest.runtime},
            {"oauthProvider", p.manifest.oauthProvider},
            {"oauthLabel", p.manifest.oauthLabel},
            {"defaultOAuthWorkerUrl", std::string(kDefaultOAuthWorkerUrl)},
            {"enabled", p.enabled},
            {"running", p.running},
            {"status", p.status},
            {"lastError", p.lastError},
            {"pid", p.pid},
            {"messagesRx", p.messagesRx},
            {"messagesTx", p.messagesTx},
            {"settings", p.settings},
            {"settingsSchema", jSettings},
            {"actions", jActions},
            {"widgets", jWidgets}
        });
    }
    return arr;
}

} // namespace

std::string IpcBridge::buildInitMessage() const {
    const auto cfg = engine_.configCopy();
    const auto snap = engine_.snapshot();
    std::lock_guard lk(iconCacheMtx_);
    sentIconIds_.clear();
    json fontsArr = json::array();
    fontsArr.push_back({{"id", ""}, {"name", "Par défaut (Système)"}});
    for (const auto& f : TileCompositor::listAvailableFonts()) {
        fontsArr.push_back({{"id", f.id}, {"name", f.name}});
    }
    json msg{
        {"type", "init"},
        {"version", std::string(kAppVersionString)},
        {"configPath", engine_.paths().configFile.string()},
        {"pluginsDir", engine_.paths().pluginsDir.string()},
        {"plugins", pluginsToJson(engine_.pluginManager().listPlugins())},
        {"availableFonts", fontsArr},
        {"config", json::parse(ConfigStore::toJsonString(cfg))},
        {"live", snapshotToJson(snap, &sentIconIds_, true)}
    };
    return msg.dump();
}

std::string IpcBridge::buildLiveMessage(const EngineLiveSnapshot& snap) const {
    std::lock_guard lk(iconCacheMtx_);
    json msg{
        {"type", "live"},
        {"live", snapshotToJson(snap, &sentIconIds_, false)}
    };
    return msg.dump();
}

void IpcBridge::startAsyncUpdateCheck(bool silentStartup) {
    auto cb = asyncReply_;
    if (!cb) return;
    std::thread([cb = std::move(cb), silentStartup]() {
        const auto r = Updater::checkLatestRelease(kGitHubRepo, currentAppVersion());
        json msg{
            {"type", "updateCheckResult"},
            {"silentStartup", silentStartup},
            {"ok", r.ok},
            {"updateAvailable", r.updateAvailable},
            {"noReleasePublished", r.noReleasePublished},
            {"currentVersion", r.currentVersion},
            {"latestVersion", r.latestVersion},
            {"releaseUrl", r.releaseUrl},
            {"downloadUrl", r.downloadUrl},
            {"assetName", r.assetName},
            {"assetSize", r.assetSize},
            {"expectedSha256", r.expectedSha256},
            {"releaseNotes", r.releaseNotes},
            {"error", r.error}
        };
        cb(msg.dump());
    }).detach();
}

std::string IpcBridge::handleUiMessage(std::string_view jsonMessage) {
    try {
        const json msg = json::parse(jsonMessage);
        const std::string cmd = msg.value("cmd", "");

        if (cmd == "getState") {
            return buildInitMessage();
        }
        if (cmd == "saveConfig" && msg.contains("config")) {
            std::string err;
            auto parsed = ConfigStore::fromJsonString(msg["config"].dump(), &err);
            if (parsed) {
                engine_.updateConfig(*parsed, true);
                return json{{"type", "ack"}, {"cmd", "saveConfig"}, {"ok", true}}.dump();
            }
            return json{{"type", "ack"}, {"cmd", "saveConfig"}, {"ok", false}, {"error", err}}.dump();
        }
        if (cmd == "setActivePage") {
            engine_.setActivePage(msg.value("page", 0));
            return {};
        }
        if (cmd == "setLcdTheme") {
            engine_.setLcdTheme(msg.value("theme", "midnight"));
            return {};
        }
        if (cmd == "setLcdFont") {
            engine_.setLcdFont(msg.value("font", ""));
            return {};
        }
        if (cmd == "setVolumeCurveGamma") {
            engine_.setVolumeCurveGamma(msg.value("gamma", 1.0f), msg.value("persist", true));
            return {};
        }
        if (cmd == "browseLcdFont") {
#ifdef _WIN32
            auto cb = asyncReply_;
            std::thread([cb = std::move(cb)]() {
                wchar_t fileBuf[MAX_PATH]{};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.lpstrFilter = L"Polices TrueType / OpenType (*.ttf;*.otf)\0*.ttf;*.otf\0Tous les fichiers (*.*)\0*.*\0\0";
                ofn.lpstrFile = fileBuf;
                ofn.nMaxFile = MAX_PATH;
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
                std::string picked;
                if (GetOpenFileNameW(&ofn) && fileBuf[0] != L'\0') {
                    std::filesystem::path p(fileBuf);
                    picked = p.generic_string();
                }
                if (cb && !picked.empty()) {
                    cb(json{
                        {"type", "browseLcdFontResult"},
                        {"path", picked},
                        {"name", std::filesystem::path(picked).stem().string()}
                    }.dump());
                }
            }).detach();
#endif
            return {};
        }
        if (cmd == "setLcdBrightness") {
            engine_.setLcdBrightness(msg.value("brightness", 100));
            return {};
        }
        if (cmd == "setLineOutSource") {
            engine_.setLineOutSource(msg.value("source", "audience"));
            return {};
        }
        if (cmd == "setLineOutMuted") {
            engine_.setLineOutMuted(msg.value("muted", false));
            return {};
        }
        if (cmd == "toggleLineOutMute") {
            engine_.toggleLineOutMute();
            return {};
        }
        if (cmd == "setOutputMute") {
            engine_.setOutputMute(msg.value("target", "line_out"), msg.value("muted", false));
            return {};
        }
        if (cmd == "toggleOutputMute") {
            engine_.toggleOutputMute(msg.value("target", "line_out"));
            return {};
        }
        if (cmd == "setAppRouting") {
            const uint32_t pid = msg.value("processId", 0u);
            const std::string exe = msg.value("exeName", "");
            const std::string ch = msg.value("channel", "");
            const bool ok = engine_.setAppRouting(pid, exe, ch);
            return json{{"type", "ack"}, {"cmd", "setAppRouting"}, {"ok", ok}}.dump();
        }
        if (cmd == "resetAppRouting") {
            const bool ok = engine_.resetAppRoutingAndVolumes();
            return json{{"type", "ack"}, {"cmd", "resetAppRouting"}, {"ok", ok}}.dump();
        }
        if (cmd == "refreshRouting") {
            engine_.requestAppRoutingRefresh();
            return {};
        }
        if (cmd == "setSourceVolume") {
            engine_.setSourceVolume(msg.value("source", ""), msg.value("volume", 1.0f), msg.value("bus", "auto"));
            return {};
        }
        if (cmd == "setSourceMute") {
            engine_.setSourceMute(msg.value("source", ""), msg.value("muted", false), msg.value("bus", "auto"));
            return {};
        }
        if (cmd == "applyMicDsp") {
            AudioDspSettings dsp;
            dsp.preset             = msg.value("preset", "custom");
            dsp.presetName         = msg.value("presetName", "");
            dsp.gainDb             = std::clamp(msg.value("gainDb", 38), 0, 60);
            dsp.gateEnabled        = msg.value("gateEnabled", true);
            dsp.gateThresholdDb    = std::clamp(msg.value("gateThresholdDb", -47.0f), -80.0f, 0.0f);
            dsp.gateAttackMs       = std::clamp(msg.value("gateAttackMs", 2.0f), 1.0f, 100.0f);
            dsp.gateReleaseMs      = std::clamp(msg.value("gateReleaseMs", 80.0f), 10.0f, 500.0f);
            dsp.compEnabled        = msg.value("compEnabled", true);
            dsp.compThresholdDb    = std::clamp(msg.value("compThresholdDb", -28.0f), -60.0f, 0.0f);
            dsp.compRatio          = std::clamp(msg.value("compRatio", 4.0f), 1.0f, 20.0f);
            dsp.compAttackMs       = std::clamp(msg.value("compAttackMs", 4.0f), 1.0f, 100.0f);
            dsp.compReleaseMs      = std::clamp(msg.value("compReleaseMs", 60.0f), 10.0f, 500.0f);
            dsp.compMakeUpDb       = std::clamp(msg.value("compMakeUpDb", 6.0f), -12.0f, 18.0f);
            dsp.limiterEnabled     = msg.value("limiterEnabled", true);
            dsp.limiterThresholdDb = std::clamp(msg.value("limiterThresholdDb", -6.0f), -24.0f, 0.0f);
            dsp.limiterAttackMs    = std::clamp(msg.value("limiterAttackMs", 1.0f), 1.0f, 100.0f);
            dsp.limiterReleaseMs   = std::clamp(msg.value("limiterReleaseMs", 60.0f), 10.0f, 300.0f);
            if (msg.contains("eqBands") && msg["eqBands"].is_array()) {
                const auto& arr = msg["eqBands"];
                for (size_t i = 0; i < std::min<size_t>(6, arr.size()); ++i) {
                    if (arr[i].is_number()) dsp.eqBands[i] = std::clamp(arr[i].get<int>(), -15, 15);
                }
            }
            if (msg.contains("parametricEq") && msg["parametricEq"].is_array()) {
                for (const auto& jb : msg["parametricEq"]) {
                    if (!jb.is_object() || dsp.parametricEq.size() >= 6) break;
                    ParametricEqBand b;
                    b.filterType  = std::clamp(jb.value("filterType", 3), 1, 5);
                    b.frequencyHz = std::clamp(jb.value("frequencyHz", 1000.0f), 20.0f, 20000.0f);
                    b.q           = std::clamp(jb.value("q", 1.4f), 0.3f, 10.0f);
                    b.gainDb      = std::clamp(jb.value("gainDb", 0.0f), -15.0f, 15.0f);
                    dsp.parametricEq.push_back(b);
                }
            }
            engine_.applyAndSaveDspSettings(dsp);
            return json{{"type", "ack"}, {"cmd", "applyMicDsp"}, {"ok", true}}.dump();
        }
        if (cmd == "saveMicPresets" && msg.contains("presets") && msg["presets"].is_array()) {
            std::vector<MicDspPreset> presets;
            for (const auto& jp : msg["presets"]) {
                if (!jp.is_object()) continue;
                MicDspPreset pr;
                pr.id = jp.value("id", "");
                pr.name = jp.value("name", pr.id);
                if (jp.contains("settings") && jp["settings"].is_object()) {
                    const auto& d = jp["settings"];
                    pr.settings.preset             = pr.id;
                    pr.settings.presetName         = pr.name;
                    pr.settings.gainDb             = std::clamp(d.value("gainDb", 36), 0, 60);
                    pr.settings.gateEnabled        = d.value("gateEnabled", true);
                    pr.settings.gateThresholdDb    = std::clamp(d.value("gateThresholdDb", -44.0f), -80.0f, 0.0f);
                    pr.settings.gateAttackMs       = std::clamp(d.value("gateAttackMs", 2.0f), 1.0f, 100.0f);
                    pr.settings.gateReleaseMs      = std::clamp(d.value("gateReleaseMs", 65.0f), 10.0f, 500.0f);
                    pr.settings.compEnabled        = d.value("compEnabled", true);
                    pr.settings.compThresholdDb    = std::clamp(d.value("compThresholdDb", -24.0f), -60.0f, 0.0f);
                    pr.settings.compRatio          = std::clamp(d.value("compRatio", 3.0f), 1.0f, 20.0f);
                    pr.settings.compAttackMs       = std::clamp(d.value("compAttackMs", 5.0f), 1.0f, 100.0f);
                    pr.settings.compReleaseMs      = std::clamp(d.value("compReleaseMs", 80.0f), 10.0f, 500.0f);
                    pr.settings.compMakeUpDb       = std::clamp(d.value("compMakeUpDb", 3.0f), -12.0f, 18.0f);
                    pr.settings.limiterEnabled     = d.value("limiterEnabled", true);
                    pr.settings.limiterThresholdDb = std::clamp(d.value("limiterThresholdDb", -3.0f), -24.0f, 0.0f);
                    pr.settings.limiterAttackMs    = std::clamp(d.value("limiterAttackMs", 1.0f), 1.0f, 100.0f);
                    pr.settings.limiterReleaseMs   = std::clamp(d.value("limiterReleaseMs", 60.0f), 10.0f, 300.0f);
                    if (d.contains("eqBands") && d["eqBands"].is_array()) {
                        for (size_t i = 0; i < std::min<size_t>(6, d["eqBands"].size()); ++i) {
                            if (d["eqBands"][i].is_number()) pr.settings.eqBands[i] = std::clamp(d["eqBands"][i].get<int>(), -15, 15);
                        }
                    }
                    if (d.contains("parametricEq") && d["parametricEq"].is_array()) {
                        for (const auto& jb : d["parametricEq"]) {
                            if (!jb.is_object() || pr.settings.parametricEq.size() >= 6) break;
                            ParametricEqBand b;
                            b.filterType  = std::clamp(jb.value("filterType", 3), 1, 5);
                            b.frequencyHz = std::clamp(jb.value("frequencyHz", 1000.0f), 20.0f, 20000.0f);
                            b.q           = std::clamp(jb.value("q", 1.4f), 0.3f, 10.0f);
                            b.gainDb      = std::clamp(jb.value("gainDb", 0.0f), -15.0f, 15.0f);
                            pr.settings.parametricEq.push_back(b);
                        }
                    }
                }
                if (!pr.id.empty() && !pr.name.empty()) presets.push_back(std::move(pr));
            }
            engine_.saveMicPresets(presets);
            return json{{"type", "ack"}, {"cmd", "saveMicPresets"}, {"ok", true}}.dump();
        }
        if (cmd == "selectMicPreset") {
            engine_.selectMicPreset(msg.value("presetId", "next"));
            return {};
        }
        if (cmd == "controlTimer") {
            engine_.controlTimer(msg.value("action", "toggle"));
            return {};
        }
        if (cmd == "listAudioDevices") {
            json arr = json::array();
            for (const auto& d : SystemMonitor::listPlaybackDevices()) {
                arr.push_back({{"id", d.id}, {"name", d.name}, {"isDefault", d.isDefault}});
            }
            return json{{"type", "audioDevices"}, {"devices", arr}}.dump();
        }
        if (cmd == "browseLaunchFile") {
            const std::string chosen = SystemMonitor::browseExecutableFile();
            return json{{"type", "browsedFile"}, {"path", chosen}}.dump();
        }
        if (cmd == "checkForUpdates") {
            startAsyncUpdateCheck(false);
            return {};
        }
        if (cmd == "installUpdate") {
            const std::string dlUrl = msg.value("downloadUrl", "");
            const std::string relUrl = msg.value("releaseUrl", "");
            const std::string assetName = msg.value("assetName", "OpenStreamControl-Setup.exe");
            const std::string sha256 = msg.value("expectedSha256", "");
            auto cb = asyncReply_;
            const auto updatesDir = engine_.paths().localDataDir / "updates";
            std::thread([dlUrl, relUrl, assetName, sha256, updatesDir, cb = std::move(cb)]() {
                if (dlUrl.empty()) {
                    const bool opened = !relUrl.empty() && Updater::launchInstallerOrUrl(relUrl);
                    if (cb) {
                        cb(json{
                            {"type", "updateInstallResult"},
                            {"ok", opened},
                            {"message", opened ? "Page GitHub Releases ouverte dans le navigateur." : "Aucune URL de telechargement disponible."}
                        }.dump());
                    }
                    return;
                }
                const auto dest = updatesDir / assetName;
                std::string err;
                const bool ok = Updater::downloadAndVerify(dlUrl, dest, sha256, &err);
                if (!ok) {
                    if (cb) cb(json{{"type", "updateInstallResult"}, {"ok", false}, {"message", err}}.dump());
                    return;
                }
                const bool launched = Updater::launchInstallerOrUrl(dest.string());
                if (cb) {
                    cb(json{
                        {"type", "updateInstallResult"},
                        {"ok", launched},
                        {"message", launched ? "Installeur verifie (SHA-256) et lance !" : "Impossible de lancer l'installeur telecharge."}
                    }.dump());
                }
            }).detach();
            return {};
        }
        if (cmd == "openUrl") {
            const std::string url = msg.value("url", "");
            if (url.starts_with("https://")) Updater::launchInstallerOrUrl(url);
            return {};
        }
        if (cmd == "listPlugins") {
            return json{
                {"type", "pluginsList"},
                {"pluginsDir", engine_.paths().pluginsDir.string()},
                {"plugins", pluginsToJson(engine_.pluginManager().listPlugins())}
            }.dump();
        }
        if (cmd == "reloadPlugins") {
            engine_.reloadPlugins();
            return json{
                {"type", "pluginsList"},
                {"pluginsDir", engine_.paths().pluginsDir.string()},
                {"plugins", pluginsToJson(engine_.pluginManager().listPlugins())}
            }.dump();
        }
        if (cmd == "setPluginEnabled") {
            const std::string pid = msg.value("pluginId", "");
            const bool en = msg.value("enabled", true);
            engine_.pluginManager().setPluginEnabled(pid, en);
            return json{
                {"type", "pluginsList"},
                {"pluginsDir", engine_.paths().pluginsDir.string()},
                {"plugins", pluginsToJson(engine_.pluginManager().listPlugins())}
            }.dump();
        }
        if (cmd == "setPluginSettings" && msg.contains("settings") && msg["settings"].is_object()) {
            const std::string pid = msg.value("pluginId", "");
            std::map<std::string, std::string> s;
            for (auto& [k, v] : msg["settings"].items()) {
                if (v.is_string()) s[k] = v.get<std::string>();
            }
            engine_.pluginManager().setPluginSettings(pid, s);
            return json{
                {"type", "pluginsList"},
                {"pluginsDir", engine_.paths().pluginsDir.string()},
                {"plugins", pluginsToJson(engine_.pluginManager().listPlugins())}
            }.dump();
        }
        if (cmd == "startPluginOAuth") {
            const std::string pid = msg.value("pluginId", "");
            const std::string provider = msg.value("provider", "");
            const std::string workerUrl = msg.value("workerUrl", std::string(kDefaultOAuthWorkerUrl));
            auto cb = asyncReply_;
            std::thread([this, pid, provider, workerUrl, cb = std::move(cb)]() {
                OAuthResult res;
                try {
                    res = (provider == "discord")
                        ? OAuthClient::runDiscordIpcFlow(workerUrl)
                        : OAuthClient::runBrowserFlow(provider, workerUrl);

                    if (res.ok && !pid.empty()) {
                        std::map<std::string, std::string> merged;
                        for (const auto& p : engine_.pluginManager().listPlugins()) {
                            if (p.manifest.id == pid) {
                                merged = p.settings;
                                break;
                            }
                        }
                        for (const auto& [k, v] : res.settingsPatch) {
                            merged[k] = v;
                        }
                        engine_.pluginManager().setPluginSettings(pid, merged);
                    }
                } catch (const std::exception& ex) {
                    res.ok = false;
                    res.error = std::string("Erreur OAuth interne: ") + ex.what();
                } catch (...) {
                    res.ok = false;
                    res.error = "Erreur OAuth interne inconnue";
                }

                if (cb) {
                    cb(json{
                        {"type", "pluginOAuthResult"},
                        {"pluginId", pid},
                        {"provider", provider},
                        {"ok", res.ok},
                        {"account", res.account},
                        {"error", res.error},
                        {"plugins", pluginsToJson(engine_.pluginManager().listPlugins())}
                    }.dump());
                }
            }).detach();
            return {};
        }
        if (cmd == "disconnectPluginOAuth") {
            const std::string pid = msg.value("pluginId", "");
            std::map<std::string, std::string> merged;
            for (const auto& p : engine_.pluginManager().listPlugins()) {
                if (p.manifest.id == pid) {
                    merged = p.settings;
                    break;
                }
            }
            merged["accessToken"] = "";
            merged["refreshToken"] = "";
            merged["oauthAccount"] = "";
            engine_.pluginManager().setPluginSettings(pid, merged);
            return json{
                {"type", "pluginsList"},
                {"pluginsDir", engine_.paths().pluginsDir.string()},
                {"plugins", pluginsToJson(engine_.pluginManager().listPlugins())}
            }.dump();
        }
        if (cmd == "openPluginsFolder") {
#ifdef _WIN32
            std::error_code ec;
            std::filesystem::create_directories(engine_.paths().pluginsDir, ec);
            ShellExecuteW(nullptr, L"open", engine_.paths().pluginsDir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
            return {};
        }
        if (cmd == "fetchPluginStore") {
            auto cb = asyncReply_;
            std::filesystem::path fallback;
#ifdef _WIN32
            wchar_t exeBuf[MAX_PATH]{};
            if (GetModuleFileNameW(nullptr, exeBuf, MAX_PATH) > 0) {
                fallback = std::filesystem::path(exeBuf).parent_path() / "store" / "plugins_catalog.json";
            }
#endif
            std::thread([cb = std::move(cb), fallback]() {
                bool usedFb = false;
                std::string err;
                std::string raw = StoreManager::fetchCatalogJson(StoreManager::kPluginsCatalogUrl, fallback, &usedFb, &err);
                json parsed = json::object();
                try { parsed = json::parse(raw); } catch (...) {}
                if (cb) {
                    cb(json{
                        {"type", "pluginStoreCatalog"},
                        {"offlineFallback", usedFb},
                        {"error", err},
                        {"plugins", parsed.value("plugins", json::array())}
                    }.dump());
                }
            }).detach();
            return {};
        }
        if (cmd == "installStorePlugin") {
            const std::string pid = msg.value("pluginId", "");
            const std::string url = msg.value("downloadUrl", "");
            const std::string sha = msg.value("sha256", "");
            auto cb = asyncReply_;
            const auto pluginsDir = engine_.paths().pluginsDir;
            const auto tmpDir = engine_.paths().localDataDir / "tmp_plugins";
            std::thread([this, pid, url, sha, pluginsDir, tmpDir, cb = std::move(cb)]() {
                std::string err;
                bool ok = StoreManager::installPluginArchive(url, sha, pid, pluginsDir, tmpDir, &err);
                if (ok) engine_.reloadPlugins();
                if (cb) {
                    cb(json{
                        {"type", "storeInstallResult"},
                        {"kind", "plugin"},
                        {"id", pid},
                        {"ok", ok},
                        {"error", err},
                        {"plugins", pluginsToJson(engine_.pluginManager().listPlugins())}
                    }.dump());
                }
            }).detach();
            return {};
        }
        if (cmd == "fetchThemeStore") {
            auto cb = asyncReply_;
            const auto themesDir = engine_.paths().configDir / "themes";
            std::filesystem::path fallback;
#ifdef _WIN32
            wchar_t exeBuf[MAX_PATH]{};
            if (GetModuleFileNameW(nullptr, exeBuf, MAX_PATH) > 0) {
                fallback = std::filesystem::path(exeBuf).parent_path() / "store" / "themes_catalog.json";
            }
#endif
            std::thread([cb = std::move(cb), fallback, themesDir]() {
                bool usedFb = false;
                std::string err;
                std::string raw = StoreManager::fetchCatalogJson(StoreManager::kThemesCatalogUrl, fallback, &usedFb, &err);
                json parsed = json::object();
                try { parsed = json::parse(raw); } catch (...) {}
                json installed = json::array();
                try { installed = json::parse(StoreManager::listInstalledThemesJson(themesDir)); } catch (...) {}
                if (cb) {
                    cb(json{
                        {"type", "themeStoreCatalog"},
                        {"offlineFallback", usedFb},
                        {"error", err},
                        {"themes", parsed.value("themes", json::array())},
                        {"installedThemes", installed}
                    }.dump());
                }
            }).detach();
            return {};
        }
        if (cmd == "installStoreTheme" && msg.contains("theme")) {
            const std::string tid = msg["theme"].value("id", "");
            const auto themesDir = engine_.paths().configDir / "themes";
            std::string err;
            const bool ok = StoreManager::installThemeJson(tid, msg["theme"].dump(), themesDir, &err);
            return json{
                {"type", "storeInstallResult"},
                {"kind", "theme"},
                {"id", tid},
                {"ok", ok},
                {"error", err}
            }.dump();
        }
        if (cmd == "resetConfig") {
            const auto def = makeDefaultConfig();
            engine_.updateConfig(def, true);
            return buildInitMessage();
        }
    } catch (const std::exception& ex) {
        return json{{"type", "error"}, {"message", ex.what()}}.dump();
    }
    return {};
}

} // namespace osc
