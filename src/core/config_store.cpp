#include "osc/config.hpp"
#include "osc/version.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

namespace osc {

namespace {

using json = nlohmann::json;

bool tilesOverlap(const TileConfig& a, const TileConfig& b) {
    return !(a.col + a.width <= b.col ||
             b.col + b.width <= a.col ||
             a.row + a.height <= b.row ||
             b.row + b.height <= a.row);
}

json toJson(const TileConfig& t) {
    return json{
        {"uid", t.uid},
        {"type", t.type},
        {"col", t.col},
        {"row", t.row},
        {"width", t.width},
        {"height", t.height},
        {"params", t.params}
    };
}

TileConfig tileFromJson(const json& j) {
    TileConfig t;
    t.uid = j.value("uid", "");
    t.type = j.value("type", "");
    t.col = std::clamp(j.value("col", 0), 0, kGridCols - 1);
    t.row = std::clamp(j.value("row", 0), 0, kGridRows - 1);
    t.width = std::clamp(j.value("width", 1), 1, kGridCols - t.col);
    t.height = std::clamp(j.value("height", 1), 1, kGridRows - t.row);
    if (j.contains("params") && j["params"].is_object()) {
        for (const auto& [k, v] : j["params"].items()) {
            if (v.is_string()) t.params[k] = v.get<std::string>();
        }
    }
    return t;
}

json toJson(const EncoderConfig& e) {
    return json{
        {"actionId", e.actionId},
        {"source", e.source},
        {"clickAction", e.clickAction},
        {"step", e.step}
    };
}

EncoderConfig encoderFromJson(const json& j) {
    EncoderConfig e;
    e.actionId = j.value("actionId", "mix_channel");
    e.source = j.value("source", "Microphone");
    e.clickAction = j.value("clickAction", "mute");
    e.step = std::clamp(j.value("step", 2), 1, 20);
    return e;
}

json toJson(const ButtonActionConfig& a) {
    return json{
        {"actionId", a.actionId},
        {"label", a.label},
        {"params", a.params}
    };
}

ButtonActionConfig buttonActionFromJson(const json& j) {
    ButtonActionConfig a;
    a.actionId = j.value("actionId", "");
    a.label = j.value("label", "");
    if (j.contains("params") && j["params"].is_object()) {
        for (const auto& [k, v] : j["params"].items()) {
            if (v.is_string()) a.params[k] = v.get<std::string>();
        }
    }
    return a;
}

json toJson(const ButtonSlotsConfig& b) {
    return json{
        {"short", b.shortPress ? toJson(*b.shortPress) : json(nullptr)},
        {"long", b.longPress ? toJson(*b.longPress) : json(nullptr)},
        {"double", b.doubleClick ? toJson(*b.doubleClick) : json(nullptr)}
    };
}

ButtonSlotsConfig buttonSlotsFromJson(const json& j) {
    ButtonSlotsConfig b;
    if (j.contains("short") && j["short"].is_object()) b.shortPress = buttonActionFromJson(j["short"]);
    if (j.contains("long") && j["long"].is_object()) b.longPress = buttonActionFromJson(j["long"]);
    if (j.contains("double") && j["double"].is_object()) b.doubleClick = buttonActionFromJson(j["double"]);
    return b;
}

json toJson(const PageConfig& p) {
    json tiles = json::array();
    for (const auto& t : p.tiles) tiles.push_back(toJson(t));

    json encoders = json::array();
    for (const auto& e : p.encoders) encoders.push_back(e ? toJson(*e) : json(nullptr));

    json buttons = json::array();
    for (const auto& b : p.buttons) buttons.push_back(toJson(b));

    return json{
        {"name", p.name},
        {"tiles", tiles},
        {"encoders", encoders},
        {"buttons", buttons}
    };
}

PageConfig pageFromJson(const json& j) {
    PageConfig p;
    p.name = j.value("name", "Page");
    if (j.contains("tiles") && j["tiles"].is_array()) {
        for (const auto& jt : j["tiles"]) {
            if (!jt.is_object()) continue;
            TileConfig t = tileFromJson(jt);
            if (canPlaceTile(p.tiles, t)) {
                p.tiles.push_back(std::move(t));
            }
        }
    }
    if (j.contains("encoders") && j["encoders"].is_array()) {
        for (size_t i = 0; i < std::min<size_t>(kEncoderCount, j["encoders"].size()); ++i) {
            if (j["encoders"][i].is_object()) {
                p.encoders[i] = encoderFromJson(j["encoders"][i]);
            }
        }
    }
    if (j.contains("buttons") && j["buttons"].is_array()) {
        for (size_t i = 0; i < std::min<size_t>(kButtonCount, j["buttons"].size()); ++i) {
            if (j["buttons"][i].is_object()) {
                p.buttons[i] = buttonSlotsFromJson(j["buttons"][i]);
            }
        }
    }
    return p;
}

json toJson(const AppConfig& cfg) {
    json pages = json::array();
    for (const auto& p : cfg.pages) pages.push_back(toJson(p));

    return json{
        {"schemaVersion", cfg.schemaVersion},
        {"appVersion", cfg.appVersion},
        {"activePage", cfg.activePage},
        {"general", {
            {"appTheme", cfg.general.appTheme},
            {"lcdTheme", cfg.general.lcdTheme},
            {"lineOutSource", cfg.general.lineOutSource},
            {"lcdBrightness", cfg.general.lcdBrightness},
            {"encoderSensitivity", cfg.general.encoderSensitivity},
            {"encoderDeadzoneTicks", cfg.general.encoderDeadzoneTicks},
            {"startWithOs", cfg.general.startWithOs},
            {"startMinimized", cfg.general.startMinimized},
            {"checkUpdatesOnStartup", cfg.general.checkUpdatesOnStartup}
        }},
        {"pages", pages}
    };
}

AppConfig appConfigFromJson(const json& j) {
    AppConfig cfg;
    cfg.schemaVersion = j.value("schemaVersion", kConfigSchemaVersion);
    cfg.appVersion = j.value("appVersion", std::string(kAppVersionString));

    if (j.contains("general") && j["general"].is_object()) {
        const auto& g = j["general"];
        cfg.general.appTheme = g.value("appTheme", "dark");
        cfg.general.lcdTheme = g.value("lcdTheme", "midnight");
        cfg.general.lineOutSource = g.value("lineOutSource", "audience");
        cfg.general.lcdBrightness = std::clamp(g.value("lcdBrightness", 100), 20, 100);
        cfg.general.encoderSensitivity = std::clamp(g.value("encoderSensitivity", 3), 1, 10);
        cfg.general.encoderDeadzoneTicks = std::clamp(g.value("encoderDeadzoneTicks", 2), 0, 8);
        cfg.general.startWithOs = g.value("startWithOs", false);
        cfg.general.startMinimized = g.value("startMinimized", true);
        cfg.general.checkUpdatesOnStartup = g.value("checkUpdatesOnStartup", true);
    }

    if (j.contains("pages") && j["pages"].is_array()) {
        for (const auto& jp : j["pages"]) {
            if (jp.is_object()) cfg.pages.push_back(pageFromJson(jp));
        }
    }

    if (cfg.pages.empty()) {
        cfg.pages = makeDefaultConfig().pages;
    }

    cfg.activePage = std::clamp(j.value("activePage", 0), 0, static_cast<int>(cfg.pages.size()) - 1);
    return cfg;
}

} // namespace

bool canPlaceTile(const std::vector<TileConfig>& existing,
                  const TileConfig& candidate,
                  std::string_view ignoreUid) {
    if (candidate.width < 1 || candidate.height < 1) return false;
    if (candidate.col < 0 || candidate.row < 0) return false;
    if (candidate.col + candidate.width > kGridCols) return false;
    if (candidate.row + candidate.height > kGridRows) return false;

    for (const auto& t : existing) {
        if (!ignoreUid.empty() && t.uid == ignoreUid) continue;
        if (tilesOverlap(t, candidate)) return false;
    }
    return true;
}

AppConfig makeDefaultConfig() {
    AppConfig cfg;
    cfg.schemaVersion = kConfigSchemaVersion;
    cfg.appVersion = std::string(kAppVersionString);
    cfg.activePage = 0;

    PageConfig p1;
    p1.name = "Page 1";
    p1.tiles = {
        TileConfig{"t_bus",   "disp_bus",   0, 0, 2, 1, {}},
        TileConfig{"t_media", "disp_media", 2, 0, 2, 1, {{"showArtist", "true"}}},
        TileConfig{"t_mic",   "disp_vu",    0, 1, 1, 2, {{"source", "Microphone"}, {"mode", "both"}}},
        TileConfig{"t_chat",  "disp_vu",    1, 1, 1, 2, {{"source", "Chat"}, {"mode", "both"}}},
        TileConfig{"t_game",  "disp_vu",    2, 1, 1, 2, {{"source", "Game"}, {"mode", "both"}}},
        TileConfig{"t_music", "disp_vu",    3, 1, 1, 2, {{"source", "Music"}, {"mode", "both"}}}
    };

    p1.encoders = {
        EncoderConfig{"mix_channel", "Microphone", "mute", 2},
        EncoderConfig{"mix_channel", "Chat",       "mute", 2},
        EncoderConfig{"mix_channel", "Game",       "mute", 2},
        EncoderConfig{"mix_channel", "Music",      "mute", 2}
    };

    p1.buttons[0].shortPress = ButtonActionConfig{"media_prev", "Precedent", {}};
    p1.buttons[1].shortPress = ButtonActionConfig{"media_play", "Play / Pause", {}};
    p1.buttons[2].shortPress = ButtonActionConfig{"media_next", "Suivant", {}};
    p1.buttons[3].shortPress = ButtonActionConfig{"nav_next", "Page suiv.", {}};
    p1.buttons[3].longPress  = ButtonActionConfig{"nav_prev", "Page prec.", {}};

    cfg.pages.push_back(std::move(p1));
    return cfg;
}

AppConfig ConfigStore::loadOrCreateDefault(const std::filesystem::path& filePath,
                                           std::string* warningOrError) {
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec)) {
        AppConfig def = makeDefaultConfig();
        std::string saveErr;
        if (!save(filePath, def, &saveErr) && warningOrError) {
            *warningOrError = saveErr;
        }
        return def;
    }

    try {
        std::ifstream in(filePath, std::ios::binary);
        if (!in) {
            if (warningOrError) *warningOrError = "Cannot open config file: " + filePath.string();
            return makeDefaultConfig();
        }
        json parsed = json::parse(in);
        return appConfigFromJson(parsed);
    } catch (const std::exception& ex) {
        if (warningOrError) *warningOrError = std::string("Corrupt config.json (backed up): ") + ex.what();
        auto backup = filePath;
        backup += ".corrupt";
        std::filesystem::rename(filePath, backup, ec);
        AppConfig def = makeDefaultConfig();
        save(filePath, def, nullptr);
        return def;
    }
}

bool ConfigStore::save(const std::filesystem::path& filePath,
                       const AppConfig& config,
                       std::string* errorOut) {
    std::error_code ec;
    if (filePath.has_parent_path()) {
        std::filesystem::create_directories(filePath.parent_path(), ec);
        if (ec) {
            if (errorOut) *errorOut = "Cannot create config directory: " + ec.message();
            return false;
        }
    }

    auto tmpPath = filePath;
    tmpPath += ".tmp";

    try {
        {
            std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
            if (!out) {
                if (errorOut) *errorOut = "Cannot open temp config file: " + tmpPath.string();
                return false;
            }
            out << toJson(config).dump(2) << '\n';
            out.flush();
            if (!out) {
                if (errorOut) *errorOut = "Failed writing temp config file";
                return false;
            }
        }

        // Atomic replace on Windows & POSIX
        if (std::filesystem::exists(filePath, ec)) {
            std::filesystem::remove(filePath, ec);
        }
        std::filesystem::rename(tmpPath, filePath, ec);
        if (ec) {
            if (errorOut) *errorOut = "Failed renaming temp config file: " + ec.message();
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        if (errorOut) *errorOut = ex.what();
        return false;
    }
}

} // namespace osc
