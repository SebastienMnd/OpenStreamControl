#include "osc/app_paths.hpp"
#include "osc/config.hpp"
#include "osc/engine.hpp"
#include "osc/hercules_xml.hpp"
#include "osc/lcd_theme.hpp"
#include "osc/plugin_manager.hpp"
#include "osc/tile_compositor.hpp"
#include "osc/updater.hpp"
#include "osc/version.hpp"
#include "osc/wasapi_audio.hpp"

#include <cmath>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int g_failed = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++g_failed;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void testSemVer() {
    auto vDev = osc::parseSemVer("v0.2.0-dev");
    auto vRel = osc::parseSemVer("0.2.0");
    auto vNext = osc::parseSemVer(osc::kAppVersionString);
    auto vMajor = osc::parseSemVer("2.0.0+build.42");

    CHECK(vDev.has_value());
    CHECK(vRel.has_value());
    CHECK(vNext.has_value());
    CHECK(vMajor.has_value());

    CHECK(vDev->toString() == "0.2.0-dev");
    CHECK(vRel->toString() == "0.2.0");
    CHECK(*vDev < *vRel);
    CHECK(*vRel < *vNext);
    CHECK(*vNext < *vMajor);
    CHECK(*vNext == osc::currentAppVersion());

    CHECK(!osc::parseSemVer("").has_value());
    CHECK(!osc::parseSemVer("1.2").has_value());
    CHECK(!osc::parseSemVer("1.2.x").has_value());
    CHECK(!osc::parseSemVer("1.2.3.4").has_value());
}

void testAppPaths() {
    // Verify real OS path resolution contains OpenStreamControl
    const auto realPaths = osc::resolveAppPaths();
    CHECK(realPaths.configDir.filename() == "OpenStreamControl");
    CHECK(realPaths.pluginsDir.filename() == "plugins");
    CHECK(realPaths.logsDir.filename() == "logs");
    CHECK(realPaths.configFile.filename() == "config.json");

    // Verify isolated override root directory creation
    const auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto tmpRoot = std::filesystem::temp_directory_path() / ("osc_test_paths_" + stamp);
    const auto paths = osc::resolveAppPaths(tmpRoot);

    std::string err;
    CHECK(osc::ensureAppDirectories(paths, &err));
    CHECK(std::filesystem::exists(paths.configDir));
    CHECK(std::filesystem::exists(paths.pluginsDir));
    CHECK(std::filesystem::exists(paths.logsDir));

    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
}

void testTileCollision() {
    std::vector<osc::TileConfig> tiles = {
        osc::TileConfig{"a", "disp_pve", 0, 0, 2, 1, {}},
        osc::TileConfig{"b", "disp_vu",  2, 0, 1, 2, {}}
    };

    // Fits in free space
    CHECK(osc::canPlaceTile(tiles, osc::TileConfig{"c", "disp_vu", 3, 0, 1, 3, {}}));
    CHECK(osc::canPlaceTile(tiles, osc::TileConfig{"d", "disp_vu", 0, 1, 2, 2, {}}));

    // Overlaps existing tile
    CHECK(!osc::canPlaceTile(tiles, osc::TileConfig{"e", "disp_vu", 1, 0, 1, 1, {}}));
    CHECK(!osc::canPlaceTile(tiles, osc::TileConfig{"f", "disp_vu", 2, 1, 2, 1, {}}));

    // Out of 4x3 bounds
    CHECK(!osc::canPlaceTile(tiles, osc::TileConfig{"g", "disp_vu", 3, 0, 2, 1, {}}));
    CHECK(!osc::canPlaceTile(tiles, osc::TileConfig{"h", "disp_vu", 0, 2, 1, 2, {}}));

    // Self-resize ignoring own UID succeeds when space is free
    CHECK(osc::canPlaceTile(tiles, osc::TileConfig{"a", "disp_pve", 0, 0, 2, 2, {}}, "a"));
    // Self-resize into neighbor fails
    CHECK(!osc::canPlaceTile(tiles, osc::TileConfig{"a", "disp_pve", 0, 0, 3, 1, {}}, "a"));
}

void testConfigStoreRoundTripAndRecovery() {
    const auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto tmpRoot = std::filesystem::temp_directory_path() / ("osc_test_cfg_" + stamp);
    const auto paths = osc::resolveAppPaths(tmpRoot);

    std::string warn;
    // 1. Missing file -> creates default config.json
    auto cfg1 = osc::ConfigStore::loadOrCreateDefault(paths.configFile, &warn);
    CHECK(warn.empty());
    CHECK(std::filesystem::exists(paths.configFile));
    CHECK(!cfg1.pages.empty());
    CHECK(cfg1.general.lcdTheme == "midnight");

    // 2. Modify & save atomically -> reload matches exactly
    cfg1.general.appTheme = "light";
    cfg1.general.lcdTheme = "amber";
    cfg1.general.lcdBrightness = 82;
    cfg1.general.startWithOs = true;
    cfg1.pages[0].buttons[0].doubleClick = osc::ButtonActionConfig{"disc_mute", "Mute", {{"mode", "toggle"}}};

    std::string saveErr;
    CHECK(osc::ConfigStore::save(paths.configFile, cfg1, &saveErr));
    CHECK(saveErr.empty());

    auto cfg2 = osc::ConfigStore::loadOrCreateDefault(paths.configFile, &warn);
    CHECK(cfg2 == cfg1);

    // 3. Corrupt JSON -> backed up to .corrupt & restored to defaults
    {
        std::ofstream corrupt(paths.configFile, std::ios::binary | std::ios::trunc);
        corrupt << "{ invalid json !!!";
    }
    warn.clear();
    auto cfg3 = osc::ConfigStore::loadOrCreateDefault(paths.configFile, &warn);
    CHECK(!warn.empty());
    auto corruptBackup = paths.configFile;
    corruptBackup += ".corrupt";
    CHECK(std::filesystem::exists(corruptBackup));
    CHECK(cfg3.general.lcdTheme == "midnight");

    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
}

void testTileCompositorAndThemes() {
    osc::TileCompositor comp;
    CHECK(comp.hasFont());

    const auto cfg = osc::makeDefaultConfig();
    osc::LiveTileData live;
    live.audioLevels = {{"Microphone", 0.84f}, {"Chat", 0.72f}, {"Game", 0.64f}, {"Music", 0.52f}};
    live.audioVolumes = {{"Microphone", 0.84f}, {"Chat", 0.72f}, {"Game", 0.50f}, {"Music", 0.52f}};
    live.audioMuted  = {{"Chat", true}};
    live.isCreatorMode = true;
    live.mediaPlaying = true;
    live.mediaTitle = "Midnight City";
    live.mediaArtist = "M83";

    std::vector<uint8_t> frameMidnight;
    std::vector<uint8_t> frameDaylight;
    std::vector<uint8_t> frameDim;

    const auto t0 = std::chrono::steady_clock::now();
    CHECK(comp.renderPage(cfg.pages[0], osc::getLcdTheme("midnight"), live, 0, 2, frameMidnight, 100));
    const auto renderMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0
    ).count();

    CHECK(frameMidnight.size() == osc::hsm::kLcdFrameBytesRgb565);
    CHECK(renderMs < 50); // Blend2D should render 480x272 in just a few ms

    CHECK(comp.renderPage(cfg.pages[0], osc::getLcdTheme("daylight"), live, 0, 2, frameDaylight, 100));
    CHECK(frameDaylight.size() == osc::hsm::kLcdFrameBytesRgb565);
    CHECK(frameMidnight != frameDaylight);

    CHECK(comp.renderPage(cfg.pages[0], osc::getLcdTheme("midnight"), live, 0, 2, frameDim, 50));
    CHECK(frameDim != frameMidnight);
}

void testHerculesXmlImporter() {
    constexpr std::string_view kSampleXml = R"xml(
<Preset presetName="Profil sympa">
 <settings noPreset="0">
  <noiseGate attackTimeMs="1" thresholdDb="-47" releaseTimeMs="57" attenuationPercent="0"/>
  <compressor thresholdDb0="-30" attackTimeMs="1" ratioPercent0="4" biasGainDb="14" releaseTimeMs="100"/>
  <micGain gainDB="10"/>
  <equalizer>
   <band Q="0.8" frequency="60" index="0" filterType="1" gainDB="0.0"/>
   <band Q="0.8" frequency="3406" index="1" filterType="2" gainDB="0.0"/>
   <band Q="1.0" frequency="99" index="2" filterType="3" gainDB="-2.7"/>
   <band Q="1.0" frequency="1073" index="3" filterType="3" gainDB="-1.7"/>
   <band Q="1.0" frequency="2491" index="4" filterType="3" gainDB="-3.2"/>
   <band Q="0.6" frequency="291" index="5" filterType="3" gainDB="-2.5"/>
  </equalizer>
  <limiter attackTimeMs="1" thresholdDb="-9" releaseTimeMs="60"/>
 </settings>
</Preset>
)xml";

    std::string err;
    auto parsed = osc::HerculesXmlPresetImporter::parseXmlString(kSampleXml, &err);
    CHECK(parsed.has_value());
    CHECK(err.empty());
    CHECK(parsed->name == "Profil sympa");
    CHECK(parsed->profile.micGainDb == 10);
    CHECK(std::fabs(parsed->profile.noiseGate.thresholdDb - (-47.0f)) < 0.01f);
    CHECK(std::fabs(parsed->profile.noiseGate.releaseMs - 57.0f) < 0.01f);
    CHECK(std::fabs(parsed->profile.compressor.thresholdDb - (-30.0f)) < 0.01f);
    CHECK(std::fabs(parsed->profile.compressor.ratio - 4.0f) < 0.01f);
    CHECK(std::fabs(parsed->profile.compressor.biasGainDb - 14.0f) < 0.01f);
    CHECK(std::fabs(parsed->profile.limiter.thresholdDb - (-9.0f)) < 0.01f);
    CHECK(parsed->profile.eqBands[0].type == osc::hsm::EqFilterType::LowCut);
    CHECK(std::fabs(parsed->profile.eqBands[2].gainDb - (-2.7f)) < 0.01f);
    CHECK(std::fabs(parsed->profile.eqBands[5].frequencyHz - 291.0f) < 0.01f);

    auto bad = osc::HerculesXmlPresetImporter::parseXmlString("<NotAPreset/>", &err);
    CHECK(!bad.has_value());
    CHECK(!err.empty());
}

void testWasapiCanonicalNamesAndInit() {
    CHECK(osc::WasapiAudioEngine::canonicalizeEndpointName("Music (Hercules Stream 200 XLR)", false) == "Music");
    CHECK(osc::WasapiAudioEngine::canonicalizeEndpointName("Microphone (Hercules Stream 200 XLR)", true) == "Microphone");
    CHECK(osc::WasapiAudioEngine::canonicalizeEndpointName("Line In (Hercules Stream 200 XLR)", true) == "Line-In");
    CHECK(osc::WasapiAudioEngine::canonicalizeEndpointName("Chat (Hercules Stream 200 XLR)", false) == "Chat");

    osc::WasapiAudioEngine engine;
    std::string err;
#ifdef _WIN32
    CHECK(engine.initialize(&err));
#else
    (void)engine.initialize(&err);
#endif
    // Polling should succeed cleanly whether hardware is plugged in or not
    const auto hw = engine.pollHardwareMeters();
    const auto apps = engine.pollAppSessions();
    (void)hw;
    (void)apps;
}

void testEngineLineOutAndConfig() {
    CHECK(osc::OpenStreamEngine::lineOutSourceToSwitchBit("audience")   == 0x08u);
    CHECK(osc::OpenStreamEngine::lineOutSourceToSwitchBit("creator")    == 0x10u);
    CHECK(osc::OpenStreamEngine::lineOutSourceToSwitchBit("microphone") == 0x20u);
    CHECK(osc::OpenStreamEngine::lineOutSourceToSwitchBit("line_in")    == 0x40u);
    CHECK(osc::OpenStreamEngine::lineOutSourceToSwitchBit("unknown")    == 0x08u);

    const auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto tmpRoot = std::filesystem::temp_directory_path() / ("osc_test_eng_" + stamp);
    {
        osc::OpenStreamEngine eng(tmpRoot);
        auto cfg = osc::makeDefaultConfig();
        cfg.general.lineOutSource = "microphone";
        CHECK(eng.updateConfig(cfg, true));
        CHECK(eng.configCopy().general.lineOutSource == "microphone");
        CHECK(std::filesystem::exists(eng.paths().configFile));
    }
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
}

void testUpdaterParsingAndSha256() {
    constexpr std::string_view kSampleJson = R"json({
        "tag_name": "v0.4.0",
        "html_url": "https://github.com/SebastienMnd/OpenStreamControl/releases/tag/v0.4.0",
        "body": "Nouveautes v0.4.0",
        "assets": [
            { "name": "OpenStreamControl-Setup-0.4.0.exe", "size": 12345678, "browser_download_url": "https://example.com/setup.exe" }
        ]
    })json";

    const auto rNew = osc::Updater::parseGitHubReleaseJson(kSampleJson, osc::SemVer{0, 3, 0, ""});
    CHECK(rNew.ok);
    CHECK(rNew.updateAvailable);
    CHECK(rNew.latestVersion == "0.4.0");
    CHECK(rNew.assetName == "OpenStreamControl-Setup-0.4.0.exe");
    CHECK(rNew.downloadUrl == "https://example.com/setup.exe");

    const auto rSame = osc::Updater::parseGitHubReleaseJson(kSampleJson, osc::SemVer{0, 4, 0, ""});
    CHECK(rSame.ok);
    CHECK(!rSame.updateAvailable);

    constexpr std::string_view kSums =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa  other.zip\n"
        "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824  OpenStreamControl-Setup-0.4.0.exe\n";
    CHECK(osc::Updater::extractSha256ForAsset(kSums, "OpenStreamControl-Setup-0.4.0.exe") ==
          "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");

    // Verify CNG BCrypt SHA-256 of "hello" == 2cf24dba...
    const auto tmpFile = std::filesystem::temp_directory_path() / "osc_sha256_test.bin";
    {
        std::ofstream out(tmpFile, std::ios::binary | std::ios::trunc);
        out << "hello";
    }
    std::string err;
    const std::string hex = osc::Updater::computeFileSha256Hex(tmpFile, &err);
    std::error_code ec;
    std::filesystem::remove(tmpFile, ec);
    CHECK(hex == "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
}

void testPluginManagerAndJsonRpc() {
    std::string pid, mid;
    CHECK(osc::parsePluginQualifiedId("plugin:com.osc.weather:weather_card", pid, mid));
    CHECK(pid == "com.osc.weather");
    CHECK(mid == "weather_card");
    CHECK(!osc::parsePluginQualifiedId("disp_vu", pid, mid));
    CHECK(!osc::parsePluginQualifiedId("plugin:broken", pid, mid));

    const auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto tmpRoot = std::filesystem::temp_directory_path() / ("osc_test_plugins_" + stamp);
    const auto pDir = tmpRoot / "plugins" / "com.test.demo";
    std::error_code ec;
    std::filesystem::create_directories(pDir, ec);
    {
        std::ofstream mf(pDir / "manifest.json", std::ios::binary | std::ios::trunc);
        mf << R"json({
            "id": "com.test.demo",
            "name": "Demo Plugin",
            "version": "1.2.3",
            "author": "Test",
            "description": "Plugin de test unitaire",
            "icon": "DM",
            "runtime": "python",
            "entry": "plugin.py",
            "settings": [
                { "key": "city", "label": "Ville", "type": "text", "default": "Paris" }
            ],
            "actions": [
                { "id": "ping", "name": "Ping", "target": "button", "params": [] }
            ],
            "widgets": [
                { "id": "card", "name": "Carte Demo", "defaultWidth": 1, "defaultHeight": 1, "params": [] }
            ]
        })json";
    }

    osc::PluginManager pm;
    pm.configure({tmpRoot / "plugins"}, tmpRoot / "plugins_state.json");
    pm.discoverPlugins();

    auto list = pm.listPlugins();
    CHECK(list.size() == 1);
    CHECK(list[0].manifest.id == "com.test.demo");
    CHECK(list[0].manifest.actions.size() == 1);
    CHECK(list[0].manifest.actions[0].fullId == "plugin:com.test.demo:ping");
    CHECK(list[0].manifest.widgets.size() == 1);
    CHECK(list[0].manifest.widgets[0].fullId == "plugin:com.test.demo:card");
    CHECK(list[0].status == "idle");
    CHECK(list[0].settings["city"] == "Paris");

    CHECK(pm.setPluginSettings("com.test.demo", {{"city", "Lyon"}}));
    CHECK(pm.setPluginEnabled("com.test.demo", false));
    auto list2 = pm.listPlugins();
    CHECK(list2[0].status == "disabled");
    CHECK(list2[0].settings["city"] == "Lyon");

    // Verify Blend2D renders a structured plugin tile without error
    osc::TileCompositor comp;
    osc::PageConfig page;
    page.name = "Plugin Page";
    page.tiles.push_back(osc::TileConfig{"pt1", "plugin:com.test.demo:card", 0, 0, 2, 1, {}});
    osc::LiveTileData live;
    osc::PluginTileState st;
    st.title = "Paris";
    st.value = "22°C";
    st.subtitle = "Clair · 48%";
    st.badge = "LIVE";
    st.accentHex = "#38BDF8";
    st.progress = 0.65f;
    live.pluginTiles["pt1"] = st;
    std::vector<uint8_t> rgb565;
    CHECK(comp.renderPage(page, osc::getLcdTheme("midnight"), live, 0, 1, rgb565, 100));
    CHECK(rgb565.size() == osc::hsm::kLcdFrameBytesRgb565);

    std::filesystem::remove_all(tmpRoot, ec);
}

} // namespace

int main() {
    testSemVer();
    testAppPaths();
    testTileCollision();
    testConfigStoreRoundTripAndRecovery();
    testTileCompositorAndThemes();
    testHerculesXmlImporter();
    testWasapiCanonicalNamesAndInit();
    testEngineLineOutAndConfig();
    testUpdaterParsingAndSha256();
    testPluginManagerAndJsonRpc();

    if (g_failed == 0) {
        std::cout << "[PASS] osc_core_tests: all Phase 2 -> 4 unit tests passed!\n";
        return 0;
    }
    std::cerr << "[FAIL] osc_core_tests: " << g_failed << " assertion(s) failed.\n";
    return 1;
}
