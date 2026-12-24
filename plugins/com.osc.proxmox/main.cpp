#include "osc_plugin_sdk.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <format>
#include <mutex>
#include <thread>

namespace {

using namespace osc::sdk;

std::string trimSlash(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

std::string normalizeToken(std::string tok) {
    if (tok.empty()) return {};
    if (!tok.starts_with("PVEAPIToken=")) return "PVEAPIToken=" + tok;
    return tok;
}

std::string getParam(const std::map<std::string, std::string>& p, const char* k, const char* def = "") {
    auto it = p.find(k);
    return (it != p.end() && !it->second.empty()) ? it->second : def;
}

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
            int intervalSec = 10;
            {
                std::unique_lock<std::mutex> lk(mtx);
                localTiles = tiles;
                for (const auto& t : localTiles) {
                    try {
                        int v = std::stoi(getParam(t.params, "refreshSec", "10"));
                        if (v >= 3) intervalSec = std::min(intervalSec, v);
                    } catch (...) {}
                }
            }

            for (const auto& t : localTiles) {
                const std::string base = trimSlash(getParam(t.params, "baseUrl"));
                const std::string auth = normalizeToken(getParam(t.params, "apiToken"));
                const std::string node = getParam(t.params, "node", "pve");

                if (base.empty() || auth.empty()) {
                    app.updateTile(t.tileUid, "PROXMOX", "CONFIG", "URL + Token", "CFG", "#F59E0B", -1.0f);
                    continue;
                }

                if (t.widgetId == "node_status") {
                    const std::string url = base + "/api2/json/nodes/" + urlEncode(node) + "/status";
                    const auto res = httpRequest("GET", url, {}, auth, 5000, true);
                    if (!res.ok) {
                        app.updateTile(t.tileUid, "PVE " + node, "ERR", res.error, "ERR", "#EF4444", -1.0f);
                        continue;
                    }
                    try {
                        auto j = json::parse(res.body);
                        const auto& d = j.at("data");
                        const double cpuPct = std::clamp(d.value("cpu", 0.0) * 100.0, 0.0, 100.0);
                        double memPct = 0.0;
                        if (d.contains("memory") && d["memory"].is_object()) {
                            const double used  = d["memory"].value("used", 0.0);
                            const double total = d["memory"].value("total", 1.0);
                            if (total > 0.0) memPct = std::clamp((used / total) * 100.0, 0.0, 100.0);
                        }
                        const std::string val = std::format("CPU {}%", static_cast<int>(std::lround(cpuPct)));
                        const std::string sub = std::format("RAM {}%", static_cast<int>(std::lround(memPct)));
                        const char* acc = (cpuPct > 85.0 || memPct > 88.0) ? "#EF4444" : "#10B981";
                        app.updateTile(t.tileUid, "PVE " + node, val, sub, "UP", acc, static_cast<float>(cpuPct / 100.0));
                    } catch (const std::exception& e) {
                        app.updateTile(t.tileUid, "PVE " + node, "PARSE", "Erreur JSON", "ERR", "#EF4444", -1.0f);
                        app.log("warn", e.what());
                    }
                } else if (t.widgetId == "guest_status") {
                    const std::string gType = getParam(t.params, "guestType", "qemu");
                    const std::string vmid  = getParam(t.params, "vmid", "100");
                    const std::string url = base + "/api2/json/nodes/" + urlEncode(node) + "/" + gType + "/" + vmid + "/status/current";
                    const auto res = httpRequest("GET", url, {}, auth, 5000, true);
                    if (!res.ok) {
                        app.updateTile(t.tileUid, "VM " + vmid, "ERR", res.error, "ERR", "#EF4444", -1.0f);
                        continue;
                    }
                    try {
                        auto j = json::parse(res.body);
                        const auto& d = j.at("data");
                        const std::string name   = d.value("name", "VM " + vmid);
                        const std::string status = d.value("status", "unknown");
                        const bool running = (status == "running");
                        const double cpuPct = std::clamp(d.value("cpu", 0.0) * 100.0, 0.0, 100.0);
                        const std::string val = running ? std::format("{}%", static_cast<int>(std::lround(cpuPct))) : "STOP";
                        const std::string sub = running ? "En cours" : "Arretee";
                        app.updateTile(t.tileUid, name, val, sub, running ? "ON" : "OFF",
                                       running ? "#10B981" : "#94A3B8",
                                       running ? static_cast<float>(cpuPct / 100.0) : -1.0f);
                    } catch (const std::exception& e) {
                        app.updateTile(t.tileUid, "VM " + vmid, "ERR", "JSON", "ERR", "#EF4444", -1.0f);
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
        if (actionId != "guest_power") return;
        const std::string base  = trimSlash(getParam(params, "baseUrl"));
        const std::string auth  = normalizeToken(getParam(params, "apiToken"));
        const std::string node  = getParam(params, "node", "pve");
        const std::string gType = getParam(params, "guestType", "qemu");
        const std::string vmid  = getParam(params, "vmid", "100");
        const std::string cmd   = getParam(params, "powerCmd", "start");
        if (base.empty() || auth.empty()) return;

        const std::string url = base + "/api2/json/nodes/" + urlEncode(node) + "/" + gType + "/" + vmid + "/status/" + cmd;
        const auto res = httpRequest("POST", url, {}, auth, 6000, true);
        if (!res.ok) app.log("error", "Proxmox " + cmd + " echoue: " + res.error);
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
