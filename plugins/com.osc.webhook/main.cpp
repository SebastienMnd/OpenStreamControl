#include "osc_plugin_sdk.hpp"

#include <format>
#include <mutex>
#include <string>
#include <vector>

using namespace osc::sdk;

int main() {
    PluginApp app;
    std::mutex mtx;
    std::vector<TileBinding> tiles;
    std::string lastVal    = "PRET";
    std::string lastSub    = "En attente";
    std::string lastBadge  = "IDLE";
    std::string lastAccent = "#94A3B8";

    auto pushTiles = [&]() {
        std::lock_guard<std::mutex> lk(mtx);
        for (const auto& t : tiles) {
            std::string title = "WEBHOOK";
            if (auto it = t.params.find("label"); it != t.params.end() && !it->second.empty()) {
                title = it->second;
            }
            app.updateTile(t.tileUid, title, lastVal, lastSub, lastBadge, lastAccent, -1.0f);
        }
    };

    app.onConfig([&](const std::map<std::string, std::string>&, const std::vector<TileBinding>& nextTiles) {
        {
            std::lock_guard<std::mutex> lk(mtx);
            tiles = nextTiles;
        }
        pushTiles();
    });

    app.onAction([&](const std::string& actionId, const std::string&, const std::map<std::string, std::string>& params) {
        if (actionId != "trigger") return;

        auto getP = [&](const char* k, const char* def = "") -> std::string {
            auto it = params.find(k);
            return (it != params.end() && !it->second.empty()) ? it->second : def;
        };

        const std::string url    = getP("url");
        const std::string method = getP("method", "POST");
        const std::string auth   = getP("authHeader");
        const std::string body   = (method == "POST" || method == "PUT") ? getP("body") : "";

        if (url.empty()) {
            {
                std::lock_guard<std::mutex> lk(mtx);
                lastVal    = "NO URL";
                lastSub    = "Configurer URL";
                lastBadge  = "ERR";
                lastAccent = "#EF4444";
            }
            pushTiles();
            return;
        }

        const auto res = httpRequest(method, url, body, auth, 6000);
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (res.statusCode > 0) {
                lastVal    = std::format("HTTP {}", res.statusCode);
                lastSub    = std::format("{} ms", res.latencyMs);
                lastBadge  = res.ok ? "OK" : "ERR";
                lastAccent = res.ok ? "#10B981" : "#EF4444";
            } else {
                lastVal    = "ERREUR";
                lastSub    = "Reseau";
                lastBadge  = "ERR";
                lastAccent = "#EF4444";
                app.log("error", res.error);
            }
        }
        pushTiles();
    });

    app.run();
    return 0;
}
