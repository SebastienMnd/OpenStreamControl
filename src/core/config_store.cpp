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
        {"step", e.step},
        {"bus", e.bus}
    };
}

EncoderConfig encoderFromJson(const json& j) {
    EncoderConfig e;
    e.actionId = j.value("actionId", "mix_channel");
    e.source = j.value("source", "Microphone");
    e.clickAction = j.value("clickAction", "mute");
    e.step = std::clamp(j.value("step", 2), 1, 20);
    e.bus = j.value("bus", "auto");
    // Migrate legacy mix_channel pointing at hardware inputs -> mix_input
    if (e.actionId == "mix_channel" &&
        (e.source == "Microphone" || e.source == "Line-In" || e.source == "Optique")) {
        e.actionId = "mix_input";
    }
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

json dspToJson(const AudioDspSettings& d) {
    json pEq = json::array();
    for (const auto& b : d.parametricEq) {
        pEq.push_back({
            {"filterType", b.filterType},
            {"frequencyHz", b.frequencyHz},
            {"q", b.q},
            {"gainDb", b.gainDb}
        });
    }
    return json{
        {"preset", d.preset},
        {"presetName", d.presetName},
        {"gainDb", d.gainDb},
        {"gateEnabled", d.gateEnabled},
        {"gateThresholdDb", d.gateThresholdDb},
        {"gateAttackMs", d.gateAttackMs},
        {"gateReleaseMs", d.gateReleaseMs},
        {"compEnabled", d.compEnabled},
        {"compThresholdDb", d.compThresholdDb},
        {"compRatio", d.compRatio},
        {"compAttackMs", d.compAttackMs},
        {"compReleaseMs", d.compReleaseMs},
        {"compMakeUpDb", d.compMakeUpDb},
        {"limiterEnabled", d.limiterEnabled},
        {"limiterThresholdDb", d.limiterThresholdDb},
        {"limiterAttackMs", d.limiterAttackMs},
        {"limiterReleaseMs", d.limiterReleaseMs},
        {"eqBands", d.eqBands},
        {"parametricEq", pEq}
    };
}

AudioDspSettings dspFromJson(const json& d) {
    AudioDspSettings out;
    out.preset             = d.value("preset", "radio");
    out.presetName         = d.value("presetName", out.preset == "flat" ? "Neutre" : (out.preset == "podcast" ? "Podcast" : "Voix Radio"));
    out.gainDb             = std::clamp(d.value("gainDb", 38), 0, 60);
    out.gateEnabled        = d.value("gateEnabled", true);
    out.gateThresholdDb    = std::clamp(d.value("gateThresholdDb", -47.0f), -80.0f, 0.0f);
    out.gateAttackMs       = std::clamp(d.value("gateAttackMs", 2.0f), 1.0f, 100.0f);
    out.gateReleaseMs      = std::clamp(d.value("gateReleaseMs", 80.0f), 10.0f, 500.0f);
    out.compEnabled        = d.value("compEnabled", true);
    out.compThresholdDb    = std::clamp(d.value("compThresholdDb", -28.0f), -60.0f, 0.0f);
    out.compRatio          = std::clamp(d.value("compRatio", 4.0f), 1.0f, 20.0f);
    out.compAttackMs       = std::clamp(d.value("compAttackMs", 4.0f), 1.0f, 100.0f);
    out.compReleaseMs      = std::clamp(d.value("compReleaseMs", 60.0f), 10.0f, 500.0f);
    out.compMakeUpDb       = std::clamp(d.value("compMakeUpDb", 6.0f), -12.0f, 18.0f);
    out.limiterEnabled     = d.value("limiterEnabled", true);
    out.limiterThresholdDb = std::clamp(d.value("limiterThresholdDb", -6.0f), -24.0f, 0.0f);
    out.limiterAttackMs    = std::clamp(d.value("limiterAttackMs", 1.0f), 1.0f, 100.0f);
    out.limiterReleaseMs   = std::clamp(d.value("limiterReleaseMs", 60.0f), 10.0f, 300.0f);
    if (d.contains("eqBands") && d["eqBands"].is_array()) {
        const auto& arr = d["eqBands"];
        for (size_t i = 0; i < std::min<size_t>(6, arr.size()); ++i) {
            if (arr[i].is_number()) out.eqBands[i] = std::clamp(arr[i].get<int>(), -15, 15);
        }
    }
    if (d.contains("parametricEq") && d["parametricEq"].is_array()) {
        for (const auto& jb : d["parametricEq"]) {
            if (!jb.is_object() || out.parametricEq.size() >= 6) break;
            ParametricEqBand b;
            b.filterType  = std::clamp(jb.value("filterType", 3), 1, 5);
            b.frequencyHz = std::clamp(jb.value("frequencyHz", 1000.0f), 20.0f, 20000.0f);
            b.q           = std::clamp(jb.value("q", 1.4f), 0.3f, 10.0f);
            b.gainDb      = std::clamp(jb.value("gainDb", 0.0f), -15.0f, 15.0f);
            out.parametricEq.push_back(b);
        }
    }
    return out;
}

std::vector<MicDspPreset> makeDefaultDspPresets() {
    AudioDspSettings radio;
    radio.preset = "radio"; radio.presetName = "Voix Radio";
    radio.gainDb = 36; radio.gateEnabled = true; radio.gateThresholdDb = -44.0f; radio.gateAttackMs = 2.0f; radio.gateReleaseMs = 65.0f;
    radio.compEnabled = true; radio.compThresholdDb = -24.0f; radio.compRatio = 3.0f; radio.compAttackMs = 5.0f; radio.compReleaseMs = 80.0f; radio.compMakeUpDb = 3.0f;
    radio.limiterEnabled = true; radio.limiterThresholdDb = -3.0f; radio.limiterReleaseMs = 60.0f;
    radio.eqBands = {1, 3, -1, -1, -2, -2};

    AudioDspSettings flat;
    flat.preset = "flat"; flat.presetName = "Neutre";
    flat.gainDb = 36; flat.gateEnabled = false; flat.gateThresholdDb = -60.0f; flat.gateAttackMs = 2.0f; flat.gateReleaseMs = 60.0f;
    flat.compEnabled = false; flat.compThresholdDb = -20.0f; flat.compRatio = 1.0f; flat.compAttackMs = 5.0f; flat.compReleaseMs = 50.0f; flat.compMakeUpDb = 0.0f;
    flat.limiterEnabled = true; flat.limiterThresholdDb = -3.0f; flat.limiterReleaseMs = 60.0f;
    flat.eqBands = {0, 0, 0, 0, 0, 0};

    AudioDspSettings podcast;
    podcast.preset = "podcast"; podcast.presetName = "Podcast";
    podcast.gainDb = 36; podcast.gateEnabled = true; podcast.gateThresholdDb = -46.0f; podcast.gateAttackMs = 2.0f; podcast.gateReleaseMs = 80.0f;
    podcast.compEnabled = true; podcast.compThresholdDb = -22.0f; podcast.compRatio = 3.0f; podcast.compAttackMs = 6.0f; podcast.compReleaseMs = 90.0f; podcast.compMakeUpDb = 3.0f;
    podcast.limiterEnabled = true; podcast.limiterThresholdDb = -3.0f; podcast.limiterReleaseMs = 60.0f;
    podcast.eqBands = {-2, 1, -2, 0, 0, -1};

    return {
        MicDspPreset{"radio", "Voix Radio", radio},
        MicDspPreset{"flat", "Neutre", flat},
        MicDspPreset{"podcast", "Podcast", podcast}
    };
}

json toJson(const AppConfig& cfg) {
    json pages = json::array();
    for (const auto& p : cfg.pages) pages.push_back(toJson(p));

    json presets = json::array();
    for (const auto& pr : cfg.dspPresets) {
        presets.push_back({{"id", pr.id}, {"name", pr.name}, {"settings", dspToJson(pr.settings)}});
    }

    return json{
        {"schemaVersion", cfg.schemaVersion},
        {"appVersion", cfg.appVersion},
        {"activePage", cfg.activePage},
        {"general", {
            {"appTheme", cfg.general.appTheme},
            {"lcdTheme", cfg.general.lcdTheme},
            {"lcdFont", cfg.general.lcdFont},
            {"lineOutSource", cfg.general.lineOutSource},
            {"lcdBrightness", cfg.general.lcdBrightness},
            {"encoderSensitivity", cfg.general.encoderSensitivity},
            {"encoderDeadzoneTicks", cfg.general.encoderDeadzoneTicks},
            {"volumeCurveGamma", cfg.general.volumeCurveGamma},
            {"startWithOs", cfg.general.startWithOs},
            {"startMinimized", cfg.general.startMinimized},
            {"checkUpdatesOnStartup", cfg.general.checkUpdatesOnStartup}
        }},
        {"dsp", dspToJson(cfg.dsp)},
        {"dspPresets", presets},
        {"mixer", {
            {"creatorVolumes", cfg.mixer.creatorVolumes},
            {"creatorMutes", cfg.mixer.creatorMutes},
            {"audienceVolumes", cfg.mixer.audienceVolumes},
            {"audienceMutes", cfg.mixer.audienceMutes}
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
        cfg.general.lcdFont = g.value("lcdFont", "");
        cfg.general.lineOutSource = g.value("lineOutSource", "audience");
        cfg.general.lcdBrightness = std::clamp(g.value("lcdBrightness", 100), 0, 100);
        cfg.general.encoderSensitivity = std::clamp(g.value("encoderSensitivity", 3), 1, 10);
        cfg.general.encoderDeadzoneTicks = std::clamp(g.value("encoderDeadzoneTicks", 2), 0, 8);
        cfg.general.volumeCurveGamma = std::clamp(g.value("volumeCurveGamma", 1.0f), 0.35f, 3.5f);
        cfg.general.startWithOs = g.value("startWithOs", false);
        cfg.general.startMinimized = g.value("startMinimized", true);
        cfg.general.checkUpdatesOnStartup = g.value("checkUpdatesOnStartup", true);
    }

    if (j.contains("dsp") && j["dsp"].is_object()) {
        cfg.dsp = dspFromJson(j["dsp"]);
    }

    if (j.contains("dspPresets") && j["dspPresets"].is_array()) {
        for (const auto& jp : j["dspPresets"]) {
            if (!jp.is_object()) continue;
            MicDspPreset pr;
            pr.id = jp.value("id", "");
            pr.name = jp.value("name", pr.id);
            if (jp.contains("settings") && jp["settings"].is_object()) {
                pr.settings = dspFromJson(jp["settings"]);
                pr.settings.preset = pr.id;
                pr.settings.presetName = pr.name;
            }
            if (!pr.id.empty() && !pr.name.empty()) cfg.dspPresets.push_back(std::move(pr));
        }
    }
    if (cfg.dspPresets.empty()) {
        cfg.dspPresets = makeDefaultDspPresets();
    }

    if (j.contains("mixer") && j["mixer"].is_object()) {
        const auto& m = j["mixer"];
        if (m.contains("creatorVolumes") && m["creatorVolumes"].is_object()) {
            for (const auto& [k, v] : m["creatorVolumes"].items()) if (v.is_number()) cfg.mixer.creatorVolumes[k] = std::clamp(v.get<float>(), 0.0f, 1.0f);
        }
        if (m.contains("creatorMutes") && m["creatorMutes"].is_object()) {
            for (const auto& [k, v] : m["creatorMutes"].items()) if (v.is_boolean()) cfg.mixer.creatorMutes[k] = v.get<bool>();
        }
        if (m.contains("audienceVolumes") && m["audienceVolumes"].is_object()) {
            for (const auto& [k, v] : m["audienceVolumes"].items()) if (v.is_number()) cfg.mixer.audienceVolumes[k] = std::clamp(v.get<float>(), 0.0f, 1.0f);
        }
        if (m.contains("audienceMutes") && m["audienceMutes"].is_object()) {
            for (const auto& [k, v] : m["audienceMutes"].items()) if (v.is_boolean()) cfg.mixer.audienceMutes[k] = v.get<bool>();
        }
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
    cfg.dspPresets = makeDefaultDspPresets();
    cfg.dsp = cfg.dspPresets.front().settings;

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
        EncoderConfig{"mix_input",   "Microphone", "mute", 2},
        EncoderConfig{"mix_channel", "Chat",       "mute", 2},
        EncoderConfig{"mix_channel", "Game",       "mute", 2},
        EncoderConfig{"mix_channel", "Music",      "mute", 2}
    };

    p1.buttons[0].shortPress  = ButtonActionConfig{"media_prev",     "Précédent",     {}};
    p1.buttons[1].shortPress  = ButtonActionConfig{"media_play",     "Play / Pause",  {}};
    p1.buttons[1].longPress   = ButtonActionConfig{"output_mute",    "Mute Line-Out", {{"target", "line_out"}}};
    p1.buttons[2].shortPress  = ButtonActionConfig{"media_next",     "Suivant",       {}};
    p1.buttons[3].shortPress  = ButtonActionConfig{"nav_next",       "Page suiv.",    {}};
    p1.buttons[3].longPress   = ButtonActionConfig{"nav_prev",       "Page préc.",    {}};
    p1.buttons[3].doubleClick = ButtonActionConfig{"lcd_next_theme", "Thème LCD",     {}};

    PageConfig p2;
    p2.name = "Page 2";
    p2.tiles = {
        TileConfig{"p2_linein",  "disp_vu",         0, 0, 1, 2, {{"source", "Line-In"},  {"mode", "both"}}},
        TileConfig{"p2_optique", "disp_vu",         1, 0, 1, 2, {{"source", "Optique"},  {"mode", "both"}}},
        TileConfig{"p2_bright",  "disp_brightness", 2, 0, 1, 2, {{"showBar", "true"}}},
        TileConfig{"p2_lo_mute", "disp_mute",       3, 0, 1, 1, {{"source", "Line-Out"}, {"mode", "mute"}}},
        TileConfig{"p2_aud_m",   "disp_mute",       3, 1, 1, 1, {{"source", "Audience"}, {"mode", "mute"}}},
        TileConfig{"p2_bus",     "disp_bus",        0, 2, 2, 1, {}},
        TileConfig{"p2_media",   "disp_media",      2, 2, 2, 1, {{"showArtist", "true"}}}
    };

    p2.encoders = {
        EncoderConfig{"mix_input",   "Line-In",    "mute",        2},
        EncoderConfig{"mix_input",   "Optique",    "mute",        2},
        EncoderConfig{"mix_channel", "System",     "mute",        2},
        EncoderConfig{"bright_ctrl", "Luminosite", "toggle_zero", 2}
    };

    p2.buttons[0].shortPress  = ButtonActionConfig{"nav_prev",       "Page préc.",    {}};
    p2.buttons[1].shortPress  = ButtonActionConfig{"output_mute",    "Mute Line-Out", {{"target", "line_out"}}};
    p2.buttons[2].shortPress  = ButtonActionConfig{"output_mute",    "Mute Audience", {{"target", "audience"}}};
    p2.buttons[2].longPress   = ButtonActionConfig{"output_mute",    "Mute Creator",  {{"target", "creator"}}};
    p2.buttons[3].shortPress  = ButtonActionConfig{"nav_next",       "Page suiv.",    {}};
    p2.buttons[3].doubleClick = ButtonActionConfig{"lcd_next_theme", "Thème LCD",     {}};

    cfg.pages.push_back(std::move(p1));
    cfg.pages.push_back(std::move(p2));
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

std::string ConfigStore::toJsonString(const AppConfig& config) {
    return toJson(config).dump();
}

std::optional<AppConfig> ConfigStore::fromJsonString(std::string_view jsonText,
                                                     std::string* errorOut) {
    try {
        json parsed = json::parse(jsonText);
        return appConfigFromJson(parsed);
    } catch (const std::exception& ex) {
        if (errorOut) *errorOut = ex.what();
        return std::nullopt;
    }
}

} // namespace osc
