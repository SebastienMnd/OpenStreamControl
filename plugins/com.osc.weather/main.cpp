#include "osc_plugin_sdk.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <format>
#include <mutex>
#include <thread>

namespace {

using namespace osc::sdk;

std::pair<const char*, const char*> wmoInfo(int code) {
    switch (code) {
        case 0:  return {"Clair", "#38BDF8"};
        case 1:  return {"Peu nuageux", "#38BDF8"};
        case 2:  return {"Nuageux", "#94A3B8"};
        case 3:  return {"Couvert", "#94A3B8"};
        case 45:
        case 48: return {"Brouillard", "#CBD5E1"};
        case 51:
        case 53:
        case 55: return {"Bruine", "#60A5FA"};
        case 61: return {"Pluie", "#3B82F6"};
        case 63: return {"Pluie mod.", "#2563EB"};
        case 65: return {"Forte pluie", "#1D4ED8"};
        case 71:
        case 73:
        case 75: return {"Neige", "#E2E8F0"};
        case 80:
        case 81:
        case 82: return {"Averses", "#3B82F6"};
        case 95:
        case 96:
        case 99: return {"Orage", "#F59E0B"};
        default: return {"Meteo", "#38BDF8"};
    }
}

bool fetchWeather(const std::string& city,
                  std::string& outName,
                  std::string& outTemp,
                  std::string& outSub,
                  std::string& outAccent,
                  std::string& outErr) {
    const std::string geoUrl =
        "https://geocoding-api.open-meteo.com/v1/search?name=" + urlEncode(city) + "&count=1&language=fr&format=json";
    auto geoRes = httpRequest("GET", geoUrl);
    if (!geoRes.ok) {
        outErr = "Geocoding: " + geoRes.error;
        return false;
    }

    double lat = 0.0, lon = 0.0;
    outName = city;
    try {
        auto j = json::parse(geoRes.body);
        if (!j.contains("results") || !j["results"].is_array() || j["results"].empty()) {
            outErr = "Ville introuvable: " + city;
            return false;
        }
        const auto& r0 = j["results"][0];
        lat = r0.value("latitude", 0.0);
        lon = r0.value("longitude", 0.0);
        outName = r0.value("name", city);
    } catch (const std::exception& e) {
        outErr = e.what();
        return false;
    }

    const std::string wxUrl = std::format(
        "https://api.open-meteo.com/v1/forecast?latitude={:.4f}&longitude={:.4f}&current=temperature_2m,relative_humidity_2m,weather_code",
        lat, lon
    );
    auto wxRes = httpRequest("GET", wxUrl);
    if (!wxRes.ok) {
        outErr = "Forecast: " + wxRes.error;
        return false;
    }

    try {
        auto j = json::parse(wxRes.body);
        const auto& cur = j.at("current");
        const double temp = cur.value("temperature_2m", 0.0);
        const int hum     = cur.value("relative_humidity_2m", 0);
        const int code    = cur.value("weather_code", 0);
        auto [lbl, acc] = wmoInfo(code);
        outTemp   = std::format("{}°C", static_cast<int>(std::lround(temp)));
        outSub    = std::format("{} · {}%", lbl, hum);
        outAccent = acc;
        return true;
    } catch (const std::exception& e) {
        outErr = e.what();
        return false;
    }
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
            int intervalSec = 600;
            {
                std::unique_lock<std::mutex> lk(mtx);
                localTiles = tiles;
                for (const auto& t : localTiles) {
                    auto it = t.params.find("refreshSec");
                    if (it != t.params.end() && !it->second.empty()) {
                        try {
                            int v = std::stoi(it->second);
                            if (v >= 30) intervalSec = std::min(intervalSec, v);
                        } catch (...) {}
                    }
                }
            }

            for (const auto& t : localTiles) {
                std::string city = "Paris";
                if (auto it = t.params.find("city"); it != t.params.end() && !it->second.empty()) {
                    city = it->second;
                }
                std::string name, temp, sub, acc, err;
                if (fetchWeather(city, name, temp, sub, acc, err)) {
                    app.updateTile(t.tileUid, name, temp, sub, "LIVE", acc, -1.0f);
                } else {
                    app.updateTile(t.tileUid, city, "ERR", "Hors ligne", "ERR", "#EF4444", -1.0f);
                    app.log("warn", err);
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
