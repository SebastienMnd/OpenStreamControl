#include "osc/ipc_bridge.hpp"
#include "osc/hercules_xml.hpp"
#include "osc/version.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>

namespace osc {

namespace {

using json = nlohmann::json;

json metersToJson(const std::vector<AudioSourceMeter>& meters) {
    json arr = json::array();
    for (const auto& m : meters) {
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
            {"iconDataUrl", m.iconDataUrl}
        });
    }
    return arr;
}

json snapshotToJson(const EngineLiveSnapshot& snap) {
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
        {"appSessions", metersToJson(snap.appSessions)},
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
        }}
    };
}

} // namespace

std::string IpcBridge::buildInitMessage() const {
    const auto cfg = engine_.configCopy();
    const auto snap = engine_.snapshot();
    json msg{
        {"type", "init"},
        {"version", std::string(kAppVersionString)},
        {"configPath", engine_.paths().configFile.string()},
        {"config", json::parse(ConfigStore::toJsonString(cfg))},
        {"live", snapshotToJson(snap)}
    };
    return msg.dump();
}

std::string IpcBridge::buildLiveMessage(const EngineLiveSnapshot& snap) const {
    json msg{
        {"type", "live"},
        {"live", snapshotToJson(snap)}
    };
    return msg.dump();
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
            dsp.limiterReleaseMs   = std::clamp(msg.value("limiterReleaseMs", 60.0f), 10.0f, 300.0f);
            if (msg.contains("eqBands") && msg["eqBands"].is_array()) {
                const auto& arr = msg["eqBands"];
                for (size_t i = 0; i < std::min<size_t>(6, arr.size()); ++i) {
                    if (arr[i].is_number()) dsp.eqBands[i] = std::clamp(arr[i].get<int>(), -12, 12);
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
                    pr.settings.limiterReleaseMs   = std::clamp(d.value("limiterReleaseMs", 60.0f), 10.0f, 300.0f);
                    if (d.contains("eqBands") && d["eqBands"].is_array()) {
                        for (size_t i = 0; i < std::min<size_t>(6, d["eqBands"].size()); ++i) {
                            if (d["eqBands"][i].is_number()) pr.settings.eqBands[i] = std::clamp(d["eqBands"][i].get<int>(), -12, 12);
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
