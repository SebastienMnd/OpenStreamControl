#include "osc_plugin_sdk.hpp"

#include <algorithm>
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
            int intervalSec = 30;
            {
                std::unique_lock<std::mutex> lk(mtx);
                localTiles = tiles;
                for (const auto& t : localTiles) {
                    try {
                        int v = std::stoi(getParam(t.params, "refreshSec", "30"));
                        if (v >= 5) intervalSec = std::min(intervalSec, v);
                    } catch (...) {}
                }
            }

            for (const auto& t : localTiles) {
                const std::string base  = trimSlash(getParam(t.params, "baseUrl"));
                const std::string slug  = getParam(t.params, "slug", "default");
                const std::string title = getParam(t.params, "title", "UPTIME");

                if (base.empty()) {
                    app.updateTile(t.tileUid, title, "CONFIG", "URL requise", "CFG", "#F59E0B", -1.0f);
                    continue;
                }

                const std::string url = base + "/api/status-page/heartbeat/" + urlEncode(slug);
                const auto res = httpRequest("GET", url, {}, {}, 5000, true);
                if (!res.ok) {
                    app.updateTile(t.tileUid, title, "ERR", res.error, "ERR", "#EF4444", -1.0f);
                    continue;
                }

                try {
                    auto j = json::parse(res.body);
                    int total = 0;
                    int upCount = 0;
                    if (j.contains("heartbeatList") && j["heartbeatList"].is_object()) {
                        for (auto& [mid, arr] : j["heartbeatList"].items()) {
                            if (!arr.is_array() || arr.empty()) continue;
                            ++total;
                            const auto& last = arr.back();
                            if (last.value("status", 0) == 1) ++upCount;
                        }
                    }
                    const bool allUp = (total > 0 && upCount == total);
                    const std::string val = total > 0 ? std::format("{}/{} UP", upCount, total) : "0 MON";
                    const std::string sub = std::format("{} ms", res.latencyMs);
                    const char* badge  = (total == 0) ? "VIDE" : (allUp ? "OK" : "DOWN");
                    const char* accent = (total == 0) ? "#94A3B8" : (allUp ? "#10B981" : "#EF4444");
                    const float prog   = total > 0 ? static_cast<float>(upCount) / static_cast<float>(total) : -1.0f;
                    app.updateTile(t.tileUid, title, val, sub, badge, accent, prog);
                } catch (const std::exception& e) {
                    app.updateTile(t.tileUid, title, "ERR", "JSON", "ERR", "#EF4444", -1.0f);
                    app.log("warn", e.what());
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

    app.onAction([&](const std::string& actionId, const std::string&, const std::map<std::string, std::string>&) {
        if (actionId == "refresh") {
            {
                std::lock_guard<std::mutex> lk(mtx);
                wake = true;
            }
            cv.notify_one();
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
