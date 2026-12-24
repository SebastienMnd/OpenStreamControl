# Guide Complet d'Utilisation du SDK — OpenStream Control (v0.5)

> **Validation 100 % réelle** : les **8 plugins officiels** livrés avec OpenStream Control (*OBS Studio*, *Discord*, *Twitch*, *Spotify*, *Proxmox VE*, *Uptime Kuma*, *Météo Live*, *Webhook / HTTP*) ont tous été développés **exclusivement** avec ce SDK public (`sdk/cpp/osc_plugin_sdk.hpp` + `manifest.json` + JSON-RPC 2.0), sans aucune API interne cachée.

---

## 1. Inventaire complet des fonctionnalités fournies par le SDK

### 1.1 Moteur d'exécution & Cycle de vie (géré automatiquement par l'hôte)
| Fonctionnalité | Comportement fourni par OpenStream Control |
| :--- | :--- |
| **Découverte automatique** | Scanne `<exe>\plugins\<id>\manifest.json` et `%APPDATA%\OpenStreamControl\plugins\<id>\manifest.json` au démarrage ou sur clic *Recharger*. |
| **Lazy-Start (0 Mo RAM au repos)** | Un plugin installé n'est démarré que lorsqu'il est activé et utilisé par au moins un bouton, un encodeur ou un tile actif. |
| **Isolation & Anti-orphelins** | Chaque plugin tourne dans un processus enfant isolé sans console (`CREATE_NO_WINDOW`), attaché à un *Win32 Job Object* (`KILL_ON_JOB_CLOSE`) sous Windows ou `PR_SET_PDEATHSIG` sous Linux. |
| **Multi-runtimes** | Supporte `"native"` (`.exe` C++/Rust/Go — **recommandé, 0 dépendance**), `"powershell"`, `"python"` et `"node"`. |
| **Boutique GitHub (SHA-256)** | Installation en 1 clic depuis `store/plugins_catalog.json` avec vérification cryptographique SHA-256 et rechargement à chaud. |

### 1.2 Système déclaratif `manifest.json` (UI générée automatiquement)
- **Modal de paramètres globaux (`settings`)** : déclare les clés API, URLs, tokens OAuth, etc. L'application affiche automatiquement une icône engrenage `⚙️` sur la catégorie du plugin, génère le formulaire modal dédié, persiste les valeurs dans `plugins_state.json` et les injecte automatiquement dans toutes les actions et widgets du plugin.
- **Types de champs natifs** : `"text"`, `"password"` (masqué), `"number"`, `"select"` (liste déroulante via `"options"`).
- **Verrouillage dynamique (`requiresSettings`)** : toute action ou widget listant des clés dans `"requiresSettings": [...]` est automatiquement grisé/verrouillé 🔒 tant que ces paramètres globaux sont vides. Un clic dessus ouvre directement le modal `⚙️`.
- **Tailles minimales (`minWidth`, `minHeight`)** : impose une taille minimale sur la grille LCD 4×3 (`1..4` × `1..3`), appliquée automatiquement au glisser-déposer et à la poignée de redimensionnement.
- **Info-bulles (`description`)** : affichées au survol dans les palettes *Action* et *Affichage*.
- **Actions multi-gestes & encodeurs** :
  - `"target": "button"` → reçoit `"gesture"` (`"short"`, `"long"`, `"double"`).
  - `"target": "encoder"` → reçoit `"delta"` (rotation signée) et `"pressed"` (clic).

### 1.3 Rendu LCD 480×272 Blend2D & Aperçu WebView temps réel
Un seul appel `app.updateTile(...)` met à jour **simultanément** l'écran physique RGB565 du **Hercules Stream 200 XLR** et l'aperçu temps réel dans l'application :
- **`title`** : titre en haut à gauche du tile.
- **`value`** : grande valeur centrale (ex. `112 mg/dL`, `22°C`, `LIVE`).
- **`subtitle`** : sous-titre coloré en bas (ex. `↗ +4 mg/dL · 2 min`).
- **`badge`** : pastille d'état en haut à droite (ex. `OK`, `HYPO`, `HYPER`, `LIVE`, `ERR`).
- **`accent`** : couleur d'accent hexadécimale `"#RRGGBB"` (ex. `#10B981` vert, `#F59E0B` orange, `#EF4444` rouge).
- **`progress`** : barre de progression `0.0f .. 1.0f` en bas du tile (`-1.0f` pour la masquer).
- **`lines`** : tableau de lignes `["14:20: 112 mg/dL ->", ...]` pour les affichages multi-lignes (historique, tchat, liste de membres).

### 1.4 Boîte à outils C++20 intégrée (`sdk/cpp/osc_plugin_sdk.hpp`)
- **`osc::sdk::PluginApp`** : boucle NDJSON JSON-RPC 2.0 thread-safe (`onConfig`, `onAction`, `onEncoder`, `onShutdown`, `updateTile`, `log`, `run`) avec **héritage automatique** des paramètres globaux dans `params`.
- **`osc::sdk::httpRequest(...)`** : client HTTP/HTTPS natif basé sur Windows **WinHTTP** (0 dépendance OpenSSL/curl), supportant `GET`/`POST`/`PUT`, timeout configurable, certificats TLS auto-signés (`allowInsecureTls`), headers personnalisés (`extraHeaders`), et mesure de latence (`latencyMs`).
- **Helpers intégrés** : `urlEncode(...)`, `base64Encode(...)`, `sha256Base64(...)` (Windows CNG `bcrypt.h`).

---

## 2. Tutoriel Complet : Créer un Plugin « GlookoXT — Suivi Glycémique »

Cet exemple complet crée un plugin natif C++20 autonome (`com.example.glookoxt`) qui :
1. Récupère les mesures glycémiques récentes depuis une API GlookoXT / Nightscout-compatible en JSON.
2. Affiche la **glycémie actuelle** (`1×1` ou plus) avec **flèche de tendance**, **badge d'état (`OK` / `BAS` / `HAUT`)**, **couleur dynamique** (vert dans la cible, orange haut, rouge hypo/hyper) et **barre de position dans la plage cible**.
3. Affiche un **historique des 5 dernières mesures** (`2×2` minimum) grâce au mode multi-lignes `lines[]`.
4. Propose un bouton **Actualiser la glycémie** pour forcer un relevé immédiat.

### 2.1 Structure du dossier du plugin
```text
com.example.glookoxt/
├── CMakeLists.txt
├── manifest.json
└── main.cpp
```

### 2.2 Fichier `manifest.json`
```json
{
  "id": "com.example.glookoxt",
  "name": "GlookoXT",
  "version": "1.0.0",
  "author": "OpenStream Community",
  "description": "Affiche la glycémie en temps réel, la tendance et l'historique depuis GlookoXT sur l'écran LCD du Stream 200 XLR.",
  "icon": "GX",
  "runtime": "native",
  "entry": "osc-plugin-glookoxt.exe",
  "settings": [
    {
      "key": "apiUrl",
      "label": "URL API GlookoXT (endpoint JSON)",
      "type": "text",
      "default": "",
      "placeholder": "https://mon-glookoxt.example.com/api/v1/entries.json?count=6"
    },
    {
      "key": "apiToken",
      "label": "Token / Clé API (optionnel)",
      "type": "password",
      "default": "",
      "placeholder": "Bearer ... ou clé API"
    },
    {
      "key": "unit",
      "label": "Unité d'affichage",
      "type": "select",
      "default": "mg/dL",
      "options": ["mg/dL", "mmol/L"]
    },
    {
      "key": "lowThreshold",
      "label": "Seuil bas — Hypo (mg/dL)",
      "type": "number",
      "default": "70"
    },
    {
      "key": "highThreshold",
      "label": "Seuil haut — Hyper (mg/dL)",
      "type": "number",
      "default": "180"
    },
    {
      "key": "refreshSec",
      "label": "Rafraîchissement (sec)",
      "type": "number",
      "default": "60"
    }
  ],
  "actions": [
    {
      "id": "refresh",
      "name": "Actualiser glycémie",
      "description": "Force une lecture immédiate des dernières valeurs glycémiques GlookoXT.",
      "target": "button",
      "requiresSettings": ["apiUrl"],
      "params": []
    }
  ],
  "widgets": [
    {
      "id": "glucose_card",
      "name": "Glycémie en direct",
      "description": "Affiche la valeur glycémique actuelle, la flèche de tendance, la couleur d'alerte et la barre cible.",
      "minWidth": 1,
      "minHeight": 1,
      "defaultWidth": 2,
      "defaultHeight": 1,
      "requiresSettings": ["apiUrl"],
      "params": []
    },
    {
      "id": "glucose_history",
      "name": "Historique Glycémie",
      "description": "Affiche les 5 dernières valeurs glycémiques horodatées (taille minimale 2×2).",
      "minWidth": 2,
      "minHeight": 2,
      "defaultWidth": 2,
      "defaultHeight": 2,
      "requiresSettings": ["apiUrl"],
      "params": []
    }
  ]
}
```

### 2.3 Code source complet `main.cpp`
```cpp
#include "osc_plugin_sdk.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <format>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace osc::sdk;

struct GlucoseEntry {
    double mgdl = 0.0;
    std::string trend;    // "Flat", "SingleUp", "DoubleUp", "SingleDown", ...
    std::string timeStr;  // "14:25"
};

std::string getP(const std::map<std::string, std::string>& p, const char* k, const char* def = "") {
    auto it = p.find(k);
    return (it != p.end() && !it->second.empty()) ? it->second : def;
}

const char* trendArrow(const std::string& dir) {
    if (dir == "DoubleUp")        return "^^";
    if (dir == "SingleUp")        return "^";
    if (dir == "FortyFiveUp")     return "/";
    if (dir == "Flat")            return "->";
    if (dir == "FortyFiveDown")   return "\\";
    if (dir == "SingleDown")      return "v";
    if (dir == "DoubleDown")      return "vv";
    return "--";
}

std::string formatTimeFromEpochMs(int64_t epochMs) {
    if (epochMs <= 0) return "--:--";
    std::time_t tt = static_cast<std::time_t>(epochMs / 1000);
    std::tm tmLocal{};
    localtime_s(&tmLocal, &tt);
    return std::format("{:02d}:{:02d}", tmLocal.tm_hour, tmLocal.tm_min);
}

std::string formatGlucose(double mgdl, const std::string& unit) {
    if (unit == "mmol/L") {
        return std::format("{:.1f} mmol", mgdl / 18.0182);
    }
    return std::format("{} mg/dL", static_cast<int>(std::lround(mgdl)));
}

bool fetchGlookoEntries(const std::string& url,
                        const std::string& token,
                        std::vector<GlucoseEntry>& outEntries,
                        std::string& outErr) {
    std::vector<std::pair<std::string, std::string>> extraHdrs;
    std::string auth;
    if (!token.empty()) {
        if (token.starts_with("Bearer ")) auth = token;
        else extraHdrs.push_back({"api-secret", token});
    }

    const auto res = httpRequest("GET", url, {}, auth, 6000, false, extraHdrs);
    if (!res.ok) {
        outErr = res.error;
        return false;
    }

    try {
        auto j = json::parse(res.body);
        const json* arr = nullptr;
        if (j.is_array()) arr = &j;
        else if (j.contains("entries") && j["entries"].is_array()) arr = &j["entries"];
        else if (j.contains("values") && j["values"].is_array()) arr = &j["values"];

        if (!arr || arr->empty()) {
            outErr = "Aucune mesure recue";
            return false;
        }

        outEntries.clear();
        for (const auto& item : *arr) {
            if (!item.is_object()) continue;
            GlucoseEntry e;
            // Compatible avec les formats GlookoXT (value / sgv / glucose)
            if (item.contains("sgv") && item["sgv"].is_number()) e.mgdl = item["sgv"].get<double>();
            else if (item.contains("value") && item["value"].is_number()) e.mgdl = item["value"].get<double>();
            else if (item.contains("glucose") && item["glucose"].is_number()) e.mgdl = item["glucose"].get<double>();
            else continue;

            e.trend = item.value("direction", item.value("trend", "Flat"));
            int64_t ts = item.value("date", item.value("timestamp", int64_t{0}));
            e.timeStr = formatTimeFromEpochMs(ts);
            outEntries.push_back(std::move(e));
            if (outEntries.size() >= 6) break;
        }
        return !outEntries.empty();
    } catch (const std::exception& e) {
        outErr = std::string("JSON invalide: ") + e.what();
        return false;
    }
}

} // namespace

int main() {
    PluginApp app;
    std::mutex mtx;
    std::condition_variable cv;
    std::map<std::string, std::string> globalSettings;
    std::vector<TileBinding> tiles;
    bool stop = false;
    bool wake = false;

    std::thread worker([&]() {
        while (true) {
            std::vector<TileBinding> localTiles;
            std::map<std::string, std::string> localSettings;
            int intervalSec = 60;
            {
                std::unique_lock<std::mutex> lk(mtx);
                localTiles = tiles;
                localSettings = globalSettings;
                try {
                    int v = std::stoi(getP(localSettings, "refreshSec", "60"));
                    if (v >= 15) intervalSec = v;
                } catch (...) {}
            }

            if (!localTiles.empty()) {
                const std::string url  = getP(localSettings, "apiUrl");
                const std::string tok  = getP(localSettings, "apiToken");
                const std::string unit = getP(localSettings, "unit", "mg/dL");
                double lowThr = 70.0, highThr = 180.0;
                try { lowThr  = std::stod(getP(localSettings, "lowThreshold", "70")); } catch (...) {}
                try { highThr = std::stod(getP(localSettings, "highThreshold", "180")); } catch (...) {}

                std::vector<GlucoseEntry> entries;
                std::string err;
                if (url.empty()) {
                    for (const auto& t : localTiles) {
                        app.updateTile(t.tileUid, "GLOOKOXT", "CONFIG", "URL requise", "CFG", "#F59E0B", -1.0f);
                    }
                } else if (!fetchGlookoEntries(url, tok, entries, err)) {
                    for (const auto& t : localTiles) {
                        app.updateTile(t.tileUid, "GLOOKOXT", "ERR", err, "ERR", "#EF4444", -1.0f);
                    }
                    app.log("warn", "GlookoXT: " + err);
                } else {
                    const auto& latest = entries[0];
                    const bool isLow  = (latest.mgdl < lowThr);
                    const bool isHigh = (latest.mgdl > highThr);
                    const char* badge  = isLow ? "HYPO" : (isHigh ? "HYPER" : "OK");
                    const char* accent = isLow ? "#EF4444" : (isHigh ? "#F59E0B" : "#10B981");

                    // Calcul du delta par rapport a la mesure precedente
                    std::string deltaStr;
                    if (entries.size() >= 2) {
                        const int diff = static_cast<int>(std::lround(latest.mgdl - entries[1].mgdl));
                        deltaStr = std::format("{:+d}", diff);
                    }
                    const std::string valTxt = formatGlucose(latest.mgdl, unit);
                    const std::string subTxt = std::format("{} {} · {}", trendArrow(latest.trend), deltaStr, latest.timeStr);

                    // Barre normalisee entre 40 et 250 mg/dL
                    const float prog = std::clamp(static_cast<float>((latest.mgdl - 40.0) / 210.0), 0.0f, 1.0f);

                    // Construction des lignes pour le widget historique 2x2
                    std::vector<std::string> histLines;
                    for (size_t i = 0; i < std::min<size_t>(entries.size(), 5); ++i) {
                        histLines.push_back(std::format("{}: {} {}",
                            entries[i].timeStr,
                            formatGlucose(entries[i].mgdl, unit),
                            trendArrow(entries[i].trend)));
                    }

                    for (const auto& t : localTiles) {
                        if (t.widgetId == "glucose_history") {
                            app.updateTile(t.tileUid, "GLOOKOXT", "", "", badge, accent, -1.0f, histLines);
                        } else {
                            app.updateTile(t.tileUid, "GLYCEMIE", valTxt, subTxt, badge, accent, prog);
                        }
                    }
                }
            }

            std::unique_lock<std::mutex> lk(mtx);
            cv.wait_for(lk, std::chrono::seconds(intervalSec), [&]() { return stop || wake; });
            if (stop) break;
            wake = false;
        }
    });

    app.onConfig([&](const std::map<std::string, std::string>& settings, const std::vector<TileBinding>& nextTiles) {
        {
            std::lock_guard<std::mutex> lk(mtx);
            globalSettings = settings;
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
```

### 2.4 Fichier `CMakeLists.txt` autonome
```cmake
cmake_minimum_required(VERSION 3.24)
project(osc-plugin-glookoxt LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)

include(FetchContent)
FetchContent_Declare(nlohmann_json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
FetchContent_MakeAvailable(nlohmann_json)

add_executable(osc-plugin-glookoxt main.cpp)
target_include_directories(osc-plugin-glookoxt PRIVATE path/to/OpenStreamControl/sdk/cpp)
target_link_libraries(osc-plugin-glookoxt PRIVATE nlohmann_json::nlohmann_json winhttp bcrypt user32)
target_compile_definitions(osc-plugin-glookoxt PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
```

### 2.5 Compilation & Installation (3 étapes)
1. Compilez le binaire autonome :
   ```powershell
   cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
   cmake --build build
   ```
2. Copiez `manifest.json` et `build\osc-plugin-glookoxt.exe` dans :
   `%APPDATA%\OpenStreamControl\plugins\com.example.glookoxt\`
3. Dans OpenStream Control, cliquez sur **Paramètres › Plugins › Recharger**, puis sur l'engrenage **`⚙️`** à droite de la catégorie **GlookoXT** pour renseigner votre URL d'API et vos seuils — les widgets **Glycémie en direct** et **Historique Glycémie (2×2)** se déverrouillent instantanément !
