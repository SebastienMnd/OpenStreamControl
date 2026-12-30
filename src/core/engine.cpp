#include "osc/engine.hpp"
#include "hsm/mixer.hpp"

#include <nlohmann/json.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <iostream>
#include <thread>

namespace osc {

namespace {
constexpr int   kWasapiWriteDebounceMs     = 300; // Prevents WASAPI poll from snapping back during fast turns
constexpr int   kMuteEnforceWindowMs       = 650; // Enforces desired mute state after click/release against UAC2 interrupt
constexpr int   kExternalMuteDedupMs       = 180; // If Stream 200 XLR UAC2 interrupt ALREADY toggled WASAPI <180ms before WinUSB poll, don't double-toggle!

// Hardcoded Stream 200 XLR firmware UAC2 mapping for physical encoders 0..3
constexpr std::array<const char*, kEncoderCount> kFirmwareEncoderSources = {
    "Microphone", "Chat", "Game", "Music"
};

constexpr std::array<const char*, 8> kHardwareBusSources = {
    "Microphone", "Line-In", "Optique", "System", "Game", "Music", "Chat", "Aux"
};

std::optional<hsm::Hsm02MixerChannel> busMixerChannel(std::string_view source, bool isCreator) noexcept {
    using Ch = hsm::Hsm02MixerChannel;
    if (isCreator) {
        if (source == "Microphone") return Ch::CreatorMic;
        if (source == "Line-In")    return Ch::CreatorLineIn;
        if (source == "Optique")    return Ch::CreatorOptical;
        if (source == "System")     return Ch::CreatorSystem;
        if (source == "Game")       return Ch::CreatorGame;
        if (source == "Music")      return Ch::CreatorMusic;
        if (source == "Chat")       return Ch::CreatorChat;
        if (source == "Aux")        return Ch::CreatorAux;
    } else {
        if (source == "Microphone") return Ch::AudienceMic;
        if (source == "Line-In")    return Ch::AudienceLineIn;
        if (source == "Optique")    return Ch::AudienceOptical;
        if (source == "System")     return Ch::AudienceSystem;
        if (source == "Game")       return Ch::AudienceGame;
        if (source == "Music")      return Ch::AudienceMusic;
        if (source == "Chat")       return Ch::AudienceChat;
        if (source == "Aux")        return Ch::AudienceAux;
    }
    return std::nullopt;
}

float sensitivityToPerTick(int level1to10) noexcept {
    // Level 3 -> ~0.0025f per raw tick (live-verified sweet spot)
    const int clamped = std::clamp(level1to10, 1, 10);
    return 0.00083f * static_cast<float>(clamped);
}

float applyVolumeCurve(float linear0to1, float gamma) noexcept {
    const float x = std::clamp(linear0to1, 0.0f, 1.0f);
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    const float g = std::clamp(gamma, 0.35f, 3.5f);
    if (std::fabs(g - 1.0f) < 0.01f) return x;
    return std::pow(x, g);
}
} // namespace

uint32_t OpenStreamEngine::lineOutSourceToSwitchBit(std::string_view sourceId) noexcept {
    // 4-way one-hot routing mask (bits 3..6 = 0x78 in cmdId=0x04, flags=0x01)
    // Verified against hsm_api_core_x64.dll (0x10246): 0=Audience(0x08), 1=Creator(0x10), 2=Mic(0x20), 3=LineIn(0x40)
    if (sourceId == "audience")   return 0x00000008u; // bit 3
    if (sourceId == "creator")    return 0x00000010u; // bit 4
    if (sourceId == "microphone") return 0x00000020u; // bit 5
    if (sourceId == "line_in")    return 0x00000040u; // bit 6
    return 0x00000008u; // default: audience
}

OpenStreamEngine::OpenStreamEngine(std::optional<std::filesystem::path> overrideAppRoot)
    : paths_(resolveAppPaths(std::move(overrideAppRoot))) {}

OpenStreamEngine::~OpenStreamEngine() {
    stop();
}

void OpenStreamEngine::setStateCallback(StateCallback cb) {
    std::lock_guard lk(mtx_);
    stateCb_ = std::move(cb);
}

bool OpenStreamEngine::start(std::string* errorOut) {
    if (running_.load()) return true;

    std::string err;
    if (!ensureAppDirectories(paths_, &err)) {
        if (errorOut) *errorOut = err;
        return false;
    }

    {
        std::lock_guard lk(mtx_);
        config_ = ConfigStore::loadOrCreateDefault(paths_.configFile, &err);
        // Preserve Windows autostart enabled by the installer so the next config save does not delete it
        if (!config_.general.startWithOs && SystemMonitor::isWindowsAutostartEnabled()) {
            config_.general.startWithOs = true;
        }
        initialHwSynced_ = false;
    }

    if (!audio_.initialize(&err)) {
        if (errorOut) *errorOut = "WASAPI init failed: " + err;
        return false;
    }

    // Seed initial volume & mute cache from WASAPI + persisted Creator/Audience DSP buses
    {
        const auto hwMeters = audio_.pollHardwareMeters();
        std::lock_guard lk(mtx_);
        for (const auto& m : hwMeters) {
            targetVol_[m.id]   = m.volume;
            targetMuted_[m.id] = m.muted;
        }
        creatorVol_       = config_.mixer.creatorVolumes;
        creatorSrcMuted_  = config_.mixer.creatorMutes;
        audienceVol_      = config_.mixer.audienceVolumes;
        audienceSrcMuted_ = config_.mixer.audienceMutes;
        for (const char* src : kHardwareBusSources) {
            const float initV = targetVol_.contains(src) ? targetVol_[src] : 0.80f;
            if (!creatorVol_.contains(src))       creatorVol_[src]       = initV;
            if (!creatorSrcMuted_.contains(src))  creatorSrcMuted_[src]  = false;
            if (!audienceVol_.contains(src))      audienceVol_[src]      = initV;
            if (!audienceSrcMuted_.contains(src)) audienceSrcMuted_[src] = false;
        }
    }

    device_.setConnectionCallback([this](bool connected, const std::string&) {
        std::lock_guard lk(mtx_);
        hwConnected_ = connected;
        if (!connected) {
            initialHwSynced_ = false;
            lastLedSolid_ = 0xFFFFFFFFu;
            lastLedBlink_ = 0xFFFFFFFFu;
        }
    });

    device_.setEventCallback([this](const hsm::InputEvent& ev, const hsm::Hsm02InputState& st) {
        handleHardwareEvent(ev, st);
    });

    device_.start();

    // Configure & discover JSON-RPC 2.0 plugins (bundled <exe>/plugins + user %APPDATA%/plugins)
    {
        std::vector<std::filesystem::path> pluginDirs;
#ifdef _WIN32
        wchar_t exeBuf[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exeBuf, MAX_PATH) > 0) {
            pluginDirs.push_back(std::filesystem::path(exeBuf).parent_path() / "plugins");
        }
#endif
        pluginDirs.push_back(paths_.pluginsDir);
        plugins_.configure(std::move(pluginDirs), paths_.configDir / "plugins_state.json");
        plugins_.setTileUpdateCallback([this](const std::string&, const PluginTileState&) {
            uiPushRequested_.store(true);
        });
        plugins_.discoverPlugins();
        syncPluginsWithConfig();
    }

    running_.store(true);
    renderThread_ = std::jthread([this](std::stop_token st) { renderLoop(st); });
    return true;
}

void OpenStreamEngine::reloadPlugins() {
    plugins_.discoverPlugins();
    syncPluginsWithConfig();
    uiPushRequested_.store(true);
}

void OpenStreamEngine::syncPluginsWithConfig() {
    AppConfig snap = configCopy();
    std::vector<std::pair<std::string, PluginTileBinding>> tileBindings;
    std::vector<std::string> refPlugins;

    for (const auto& page : snap.pages) {
        for (const auto& t : page.tiles) {
            std::string pid, wid;
            if (parsePluginQualifiedId(t.type, pid, wid)) {
                PluginTileBinding b;
                b.tileUid  = t.uid;
                b.widgetId = wid;
                b.width    = t.width;
                b.height   = t.height;
                b.params   = t.params;
                tileBindings.emplace_back(pid, std::move(b));
            }
        }
        for (const auto& enc : page.encoders) {
            if (!enc) continue;
            std::string pid, aid;
            if (parsePluginQualifiedId(enc->actionId, pid, aid)) refPlugins.push_back(pid);
        }
        for (const auto& btn : page.buttons) {
            for (const auto& slot : {btn.shortPress, btn.longPress, btn.doubleClick}) {
                if (!slot) continue;
                std::string pid, aid;
                if (parsePluginQualifiedId(slot->actionId, pid, aid)) refPlugins.push_back(pid);
            }
        }
    }
    plugins_.syncActiveUsage(tileBindings, refPlugins);
}

void OpenStreamEngine::stop() {
    if (!running_.exchange(false)) return;
    plugins_.stopAll();
    if (renderThread_.joinable()) {
        renderThread_.request_stop();
        renderThread_.join();
    }
    // Persist latest Creator/Audience mixer state on clean shutdown
    if (mixerDirty_.exchange(false)) {
        AppConfig snap;
        {
            std::lock_guard lk(mtx_);
            config_.mixer.creatorVolumes  = creatorVol_;
            config_.mixer.creatorMutes    = creatorSrcMuted_;
            config_.mixer.audienceVolumes = audienceVol_;
            config_.mixer.audienceMutes   = audienceSrcMuted_;
            snap = config_;
        }
        (void)ConfigStore::save(paths_.configFile, snap);
    }
    device_.stop();
}

AppConfig OpenStreamEngine::configCopy() const {
    std::lock_guard lk(mtx_);
    return config_;
}

bool OpenStreamEngine::updateConfig(const AppConfig& newConfig, bool persistToDisk) {
    bool muted = false;
    AppConfig snapToSave;
    {
        std::lock_guard lk(mtx_);
        const auto prevDsp = config_.dsp;
        const auto prevPresets = config_.dspPresets;
        const auto prevMixer = config_.mixer;
        config_ = newConfig;
        // Preserve persisted DSP, presets & live bus mixer state unless explicitly reset
        if (newConfig.mixer.creatorVolumes.empty() && !prevMixer.creatorVolumes.empty()) {
            config_.mixer = prevMixer;
            config_.mixer.creatorVolumes  = creatorVol_;
            config_.mixer.creatorMutes    = creatorSrcMuted_;
            config_.mixer.audienceVolumes = audienceVol_;
            config_.mixer.audienceMutes   = audienceSrcMuted_;
        }
        if (newConfig.dsp == AudioDspSettings{} && !(prevDsp == AudioDspSettings{})) {
            config_.dsp = prevDsp;
        }
        if (newConfig.dspPresets.empty() && !prevPresets.empty()) {
            config_.dspPresets = prevPresets;
        }
        if (!config_.pages.empty()) {
            config_.activePage = std::clamp(config_.activePage, 0, static_cast<int>(config_.pages.size()) - 1);
        }
        muted = lineOutMuted_;
        snapToSave = config_;
    }
    // Apply hardware Line-Out routing immediately (only touch RoutingMask 0x78!)
    device_.postMixerSwitches(hsm::Hsm02MixerSwitch::RoutingMask,
                              lineOutSourceToSwitchBit(snapToSave.general.lineOutSource));
    (void)muted;
    // Sync Windows user startup Registry entry (HKCU\...\Run)
    if (persistToDisk) {
        (void)SystemMonitor::setWindowsAutostart(snapToSave.general.startWithOs, snapToSave.general.startMinimized);
    }
    syncPluginsWithConfig();
    uiPushRequested_.store(true);
    if (persistToDisk) {
        return ConfigStore::save(paths_.configFile, snapToSave);
    }
    return true;
}

void OpenStreamEngine::setActivePage(int pageIndex) {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        if (config_.pages.empty()) return;
        config_.activePage = std::clamp(pageIndex, 0, static_cast<int>(config_.pages.size()) - 1);
        snap = config_;
    }
    uiPushRequested_.store(true);
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::nextPage() {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        if (config_.pages.size() <= 1) return;
        config_.activePage = (config_.activePage + 1) % static_cast<int>(config_.pages.size());
        snap = config_;
    }
    uiPushRequested_.store(true);
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::prevPage() {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        if (config_.pages.size() <= 1) return;
        const int n = static_cast<int>(config_.pages.size());
        config_.activePage = (config_.activePage - 1 + n) % n;
        snap = config_;
    }
    uiPushRequested_.store(true);
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::setLcdTheme(std::string_view themeId) {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        config_.general.lcdTheme = std::string(themeId);
        snap = config_;
    }
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::setLcdFont(std::string_view fontId) {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        config_.general.lcdFont = std::string(fontId);
        snap = config_;
    }
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::setVolumeCurveGamma(float gamma, bool persist) {
    const float clamped = std::clamp(gamma, 0.35f, 3.5f);
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        config_.general.volumeCurveGamma = clamped;
        const auto now = std::chrono::steady_clock::now();
        for (const char* src : kHardwareBusSources) {
            const float creCurved = applyVolumeCurve(creatorVol_[src], clamped);
            const float audCurved = applyVolumeCurve(audienceVol_[src], clamped);
            if (auto ch = busMixerChannel(src, true)) {
                device_.postMixerVolume(*ch, creCurved * 100.0f);
            }
            if (auto ch = busMixerChannel(src, false)) {
                device_.postMixerVolume(*ch, audCurved * 100.0f);
            }
            if (std::string_view(src) == "Microphone") {
                targetVol_[src] = audCurved;
            } else {
                targetVol_[src] = creCurved;
            }
            lastUserEdit_[src] = now;
            pendingVolWrite_[src] = true;
        }
        snap = config_;
    }
    if (persist) {
        (void)ConfigStore::save(paths_.configFile, snap);
    }
}

void OpenStreamEngine::cycleLcdTheme() {
    std::string nextId;
    {
        std::lock_guard lk(mtx_);
        size_t idx = 0;
        for (size_t i = 0; i < kLcdThemes.size(); ++i) {
            if (kLcdThemes[i].id == config_.general.lcdTheme) {
                idx = (i + 1) % kLcdThemes.size();
                break;
            }
        }
        nextId = std::string(kLcdThemes[idx].id);
    }
    setLcdTheme(nextId);
}

void OpenStreamEngine::setLcdBrightness(int percent0to100) {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        config_.general.lcdBrightness = std::clamp(percent0to100, 0, 100);
        if (config_.general.lcdBrightness > 0) {
            prevBrightness_ = config_.general.lcdBrightness;
        }
        snap = config_;
    }
    uiPushRequested_.store(true);
    (void)ConfigStore::save(paths_.configFile, snap);
}

bool OpenStreamEngine::setAppRouting(uint32_t processId, std::string_view exeName, std::string_view targetChannel) {
    const bool ok = audio_.setAppRouting(processId, exeName, targetChannel);
    appPollRequested_.store(true);
    uiPushRequested_.store(true);
    return ok;
}

bool OpenStreamEngine::resetAppRoutingAndVolumes() {
    const bool ok = audio_.resetAllAppRoutingAndVolumes();
    appPollRequested_.store(true);
    uiPushRequested_.store(true);
    return ok;
}

void OpenStreamEngine::requestAppRoutingRefresh() {
    appPollRequested_.store(true);
    uiPushRequested_.store(true);
}

void OpenStreamEngine::setLineOutSource(std::string_view sourceId) {
    AppConfig snap;
    bool muted = false;
    {
        std::lock_guard lk(mtx_);
        config_.general.lineOutSource = std::string(sourceId);
        snap = config_;
        muted = lineOutMuted_;
    }
    device_.postMixerSwitches(hsm::Hsm02MixerSwitch::RoutingMask,
                              lineOutSourceToSwitchBit(sourceId));
    (void)muted;
    uiPushRequested_.store(true);
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::setLineOutMuted(bool muted) {
    setOutputMute("line_out", muted);
}

void OpenStreamEngine::toggleLineOutMute() {
    toggleOutputMute("line_out");
}

void OpenStreamEngine::setOutputMute(std::string_view outputTarget, bool muted) {
    std::string sourceId;
    {
        std::lock_guard lk(mtx_);
        sourceId = config_.general.lineOutSource;
        if (outputTarget == "creator") {
            creatorMuted_ = muted;
        } else if (outputTarget == "audience") {
            audienceMuted_ = muted;
        } else {
            lineOutMuted_ = muted;
        }
    }

    if (outputTarget == "creator") {
        using Ch = hsm::Hsm02MixerChannel;
        for (Ch ch : {Ch::CreatorMic, Ch::CreatorLineIn, Ch::CreatorOptical,
                      Ch::CreatorSystem, Ch::CreatorGame, Ch::CreatorMusic,
                      Ch::CreatorChat, Ch::CreatorAux}) {
            device_.postMixerMute(ch, muted);
        }
        setSourceMute("Creator", muted);
    } else if (outputTarget == "audience") {
        using Ch = hsm::Hsm02MixerChannel;
        for (Ch ch : {Ch::AudienceMic, Ch::AudienceLineIn, Ch::AudienceOptical,
                      Ch::AudienceSystem, Ch::AudienceGame, Ch::AudienceMusic,
                      Ch::AudienceChat, Ch::AudienceAux}) {
            device_.postMixerMute(ch, muted);
        }
        setSourceMute("Audience", muted);
    } else {
        // Verified live via --test-lineout: Channel 21 (MasterLineOut) physically cuts LINE-OUT!
        device_.postMixerMute(hsm::Hsm02MixerChannel::MasterLineOut, muted);
        device_.postMixerVolume(hsm::Hsm02MixerChannel::MasterLineOut, muted ? 0.0f : 100.0f);
    }
    uiPushRequested_.store(true);
}

void OpenStreamEngine::toggleOutputMute(std::string_view outputTarget) {
    bool nextMuted = false;
    {
        std::lock_guard lk(mtx_);
        if (outputTarget == "creator") {
            nextMuted = !creatorMuted_;
        } else if (outputTarget == "audience") {
            nextMuted = !audienceMuted_;
        } else {
            nextMuted = !lineOutMuted_;
        }
    }
    setOutputMute(outputTarget, nextMuted);
}

void OpenStreamEngine::setSourceVolume(std::string_view sourceName, float volume0to1, std::string_view busMode) {
    const std::string key(sourceName);
    const float clamped = std::clamp(volume0to1, 0.0f, 1.0f);
    float curved = clamped;
    bool applyCreator = false;
    bool applyAudience = false;
    const bool isHwBus = busMixerChannel(key, true).has_value();

    {
        std::lock_guard lk(mtx_);
        curved = applyVolumeCurve(clamped, config_.general.volumeCurveGamma);
        if (isHwBus) {
            const bool activeIsCreator = isCreatorMode_;
            applyCreator  = (busMode == "creator" || busMode == "both" || (busMode == "auto" && activeIsCreator));
            applyAudience = (busMode == "audience" || busMode == "both" || (busMode == "auto" && !activeIsCreator));
            if (applyCreator) {
                creatorVol_[key] = clamped;
                if (key != "Microphone") {
                    targetVol_[key] = curved;
                    lastUserEdit_[key] = std::chrono::steady_clock::now();
                    pendingVolWrite_[key] = true;
                }
            }
            if (applyAudience) {
                audienceVol_[key] = clamped;
                if (key == "Microphone") {
                    targetVol_[key] = curved;
                    lastUserEdit_[key] = std::chrono::steady_clock::now();
                    pendingVolWrite_[key] = true;
                }
            }
        } else {
            targetVol_[key] = curved;
            lastUserEdit_[key] = std::chrono::steady_clock::now();
            pendingVolWrite_[key] = true;
        }
    }
    if (applyCreator) {
        if (auto ch = busMixerChannel(key, true)) device_.postMixerVolume(*ch, curved * 100.0f);
        mixerDirty_.store(true);
    }
    if (applyAudience) {
        if (auto ch = busMixerChannel(key, false)) device_.postMixerVolume(*ch, curved * 100.0f);
        mixerDirty_.store(true);
    }
    uiPushRequested_.store(true);
}

void OpenStreamEngine::setSourceMute(std::string_view sourceName, bool muted, std::string_view busMode) {
    const std::string key(sourceName);
    bool applyCreator = false;
    bool applyAudience = false;
    const bool isHwBus = busMixerChannel(key, true).has_value();

    {
        std::lock_guard lk(mtx_);
        if (isHwBus) {
            const bool activeIsCreator = isCreatorMode_;
            applyCreator  = (busMode == "creator" || busMode == "both" || (busMode == "auto" && activeIsCreator));
            applyAudience = (busMode == "audience" || busMode == "both" || (busMode == "auto" && !activeIsCreator));
            if (applyCreator) {
                creatorSrcMuted_[key] = muted;
                if (key != "Microphone") {
                    targetMuted_[key] = muted;
                    lastMuteEdit_[key] = std::chrono::steady_clock::now();
                    pendingMuteWrite_[key] = true;
                }
            }
            if (applyAudience) {
                audienceSrcMuted_[key] = muted;
                if (key == "Microphone") {
                    targetMuted_[key] = muted;
                    lastMuteEdit_[key] = std::chrono::steady_clock::now();
                    pendingMuteWrite_[key] = true;
                }
            }
        } else {
            targetMuted_[key] = muted;
            lastMuteEdit_[key] = std::chrono::steady_clock::now();
            pendingMuteWrite_[key] = true;
        }
    }
    if (applyCreator) {
        if (auto ch = busMixerChannel(key, true)) device_.postMixerMute(*ch, muted);
        mixerDirty_.store(true);
    }
    if (applyAudience) {
        if (auto ch = busMixerChannel(key, false)) device_.postMixerMute(*ch, muted);
        mixerDirty_.store(true);
    }
    uiPushRequested_.store(true);
}

hsm::MicDspProfile OpenStreamEngine::dspSettingsToProfile(const AudioDspSettings& d) noexcept {
    hsm::MicDspProfile prof = hsm::MicDspProfile::flatDefault();
    prof.micGainDb = std::clamp(d.gainDb, 0, 60);
    if (!d.gateEnabled) {
        prof.noiseGate.thresholdDb = -100.0f;
    } else {
        prof.noiseGate.thresholdDb = std::clamp(d.gateThresholdDb, -80.0f, 0.0f);
        prof.noiseGate.attackMs    = std::clamp(d.gateAttackMs, 1.0f, 100.0f);
        prof.noiseGate.releaseMs   = std::clamp(d.gateReleaseMs, 10.0f, 500.0f);
    }
    if (!d.compEnabled) {
        prof.compressor.ratio = 1.0f;
        prof.compressor.biasGainDb = 0.0f;
    } else {
        prof.compressor.thresholdDb = std::clamp(d.compThresholdDb, -60.0f, 0.0f);
        prof.compressor.ratio       = std::clamp(d.compRatio, 1.0f, 20.0f);
        prof.compressor.attackMs    = std::clamp(d.compAttackMs, 1.0f, 100.0f);
        prof.compressor.releaseMs   = std::clamp(d.compReleaseMs, 10.0f, 500.0f);
        prof.compressor.biasGainDb  = std::clamp(d.compMakeUpDb, -12.0f, 18.0f);
    }
    if (!d.limiterEnabled) {
        prof.limiter.thresholdDb = 0.0f;
    } else {
        prof.limiter.thresholdDb = std::clamp(d.limiterThresholdDb, -24.0f, 0.0f);
        prof.limiter.attackMs    = std::clamp(d.limiterAttackMs, 1.0f, 100.0f);
        prof.limiter.releaseMs   = std::clamp(d.limiterReleaseMs, 10.0f, 300.0f);
    }
    if (!d.parametricEq.empty()) {
        for (size_t i = 0; i < 6; ++i) {
            if (i < d.parametricEq.size()) {
                const auto& b = d.parametricEq[i];
                prof.eqBands[i].type = static_cast<hsm::EqFilterType>(std::clamp(b.filterType, 1, 5));
                prof.eqBands[i].frequencyHz = std::clamp(b.frequencyHz, 20.0f, 20000.0f);
                prof.eqBands[i].q           = std::clamp(b.q, 0.3f, 10.0f);
                prof.eqBands[i].gainDb      = std::clamp(b.gainDb, -15.0f, 15.0f);
            } else {
                prof.eqBands[i].type        = hsm::EqFilterType::Peak;
                prof.eqBands[i].frequencyHz = 1000.0f;
                prof.eqBands[i].q           = 1.4f;
                prof.eqBands[i].gainDb      = 0.0f;
            }
        }
    } else {
        static constexpr std::array<float, 6> kEqFreqs = {63.0f, 160.0f, 400.0f, 1000.0f, 3200.0f, 10000.0f};
        for (size_t i = 0; i < 6; ++i) {
            prof.eqBands[i].frequencyHz = kEqFreqs[i];
            prof.eqBands[i].type = (i == 0) ? hsm::EqFilterType::LowShelf
                                 : (i == 5) ? hsm::EqFilterType::HighShelf
                                            : hsm::EqFilterType::Peak;
            prof.eqBands[i].gainDb = static_cast<float>(std::clamp(d.eqBands[i], -15, 15));
        }
    }
    return prof;
}

void OpenStreamEngine::applyMicDspProfile(const hsm::MicDspProfile& profile) {
    device_.postMicDsp(profile);
}

void OpenStreamEngine::applyAndSaveDspSettings(const AudioDspSettings& dsp) {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        config_.dsp = dsp;
        // Resolve human-readable preset name if matching a saved preset
        if (config_.dsp.presetName.empty()) {
            for (const auto& pr : config_.dspPresets) {
                if (pr.id == config_.dsp.preset) { config_.dsp.presetName = pr.name; break; }
            }
        }
        snap = config_;
    }
    device_.postMicDsp(dspSettingsToProfile(dsp));
    uiPushRequested_.store(true);
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::saveMicPresets(const std::vector<MicDspPreset>& presets) {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        if (!presets.empty()) config_.dspPresets = presets;
        for (const auto& pr : config_.dspPresets) {
            if (pr.id == config_.dsp.preset) {
                config_.dsp.presetName = pr.name;
                break;
            }
        }
        snap = config_;
    }
    uiPushRequested_.store(true);
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::selectMicPreset(std::string_view presetId) {
    std::optional<AudioDspSettings> target;
    {
        std::lock_guard lk(mtx_);
        if (config_.dspPresets.empty()) return;
        if (presetId.empty() || presetId == "next") {
            size_t cur = 0;
            for (size_t i = 0; i < config_.dspPresets.size(); ++i) {
                if (config_.dspPresets[i].id == config_.dsp.preset) { cur = i; break; }
            }
            const auto& nextPr = config_.dspPresets[(cur + 1) % config_.dspPresets.size()];
            target = nextPr.settings;
            target->preset = nextPr.id;
            target->presetName = nextPr.name;
        } else {
            for (const auto& pr : config_.dspPresets) {
                if (pr.id == presetId || pr.name == presetId) {
                    target = pr.settings;
                    target->preset = pr.id;
                    target->presetName = pr.name;
                    break;
                }
            }
        }
    }
    if (target) applyAndSaveDspSettings(*target);
}

void OpenStreamEngine::controlTimer(std::string_view action) {
    std::lock_guard lk(mtx_);
    const auto now = std::chrono::steady_clock::now();
    if (action == "reset") {
        timerRunning_ = false;
        timerAccumMs_ = 0;
    } else if (action == "start") {
        if (!timerRunning_) {
            timerRunning_ = true;
            timerStartTime_ = now;
        }
    } else if (action == "pause") {
        if (timerRunning_) {
            timerAccumMs_ += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - timerStartTime_).count());
            timerRunning_ = false;
        }
    } else { // "toggle"
        if (timerRunning_) {
            timerAccumMs_ += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - timerStartTime_).count());
            timerRunning_ = false;
        } else {
            timerRunning_ = true;
            timerStartTime_ = now;
        }
    }
    uiPushRequested_.store(true);
}

void OpenStreamEngine::applyMixPreset(std::string_view snapshotJson) {
    if (snapshotJson.empty()) return;
    try {
        const auto j = nlohmann::json::parse(snapshotJson);
        std::lock_guard lk(mtx_);
        auto applyBus = [&](const char* key, bool isCre) {
            if (!j.contains(key) || !j[key].is_object()) return;
            for (const auto& [src, val] : j[key].items()) {
                if (!val.is_object()) continue;
                auto ch = busMixerChannel(src, isCre);
                if (!ch) continue;
                if (val.contains("v") && val["v"].is_number()) {
                    const float v = std::clamp(val["v"].get<float>(), 0.0f, 1.0f);
                    if (isCre) creatorVol_[src] = v; else audienceVol_[src] = v;
                    device_.postMixerVolume(*ch, applyVolumeCurve(v, config_.general.volumeCurveGamma) * 100.0f);
                }
                if (val.contains("m") && val["m"].is_boolean()) {
                    const bool m = val["m"].get<bool>();
                    if (isCre) creatorSrcMuted_[src] = m; else audienceSrcMuted_[src] = m;
                    device_.postMixerMute(*ch, m);
                }
            }
        };
        applyBus("creator", true);
        applyBus("audience", false);
        mixerDirty_.store(true);
        uiPushRequested_.store(true);
    } catch (...) {}
}

void OpenStreamEngine::executeMultiAction(std::string_view stepsJson) {
    if (stepsJson.empty()) return;
    std::string copy(stepsJson);
    std::thread([this, copy = std::move(copy)]() {
        try {
            const auto arr = nlohmann::json::parse(copy);
            if (!arr.is_array()) return;
            for (const auto& item : arr) {
                if (!running_.load()) break;
                if (!item.is_object()) continue;
                const std::string kind = item.value("kind", "");
                if (kind == "delay") {
                    const int ms = std::clamp(item.value("ms", 250), 10, 10000);
                    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                    continue;
                }
                ButtonActionConfig sub;
                sub.actionId = kind;
                if (item.contains("params") && item["params"].is_object()) {
                    for (const auto& [k, v] : item["params"].items()) {
                        if (v.is_string()) sub.params[k] = v.get<std::string>();
                        else sub.params[k] = v.dump();
                    }
                }
                executeButtonAction(sub);
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
        } catch (...) {}
    }).detach();
}

EngineLiveSnapshot OpenStreamEngine::snapshot() const {
    std::lock_guard lk(mtx_);
    return lastSnapshot_;
}

void OpenStreamEngine::updateHardwareLedsLocked(const hsm::Hsm02InputState& st) {
    using namespace hsm;
    uint32_t solid = Hsm02Led::volumeRingForLevel(st.volumeNormalized);
    solid |= st.isCreatorMode ? Hsm02Led::Creator : Hsm02Led::Audience;
    uint32_t blink = st.isVolumeMuted ? Hsm02Led::VolRingMask : 0u;

    if (solid != lastLedSolid_ || blink != lastLedBlink_) {
        lastLedSolid_ = solid;
        lastLedBlink_ = blink;
        device_.postLeds(Hsm02Led::AllMask, solid, blink);
    }
}

void OpenStreamEngine::syncHardwareOnConnect() {
    auto stOpt = device_.lastInputState();
    if (!stOpt.has_value()) return;

    std::string lineOut;
    bool loMuted = false;
    {
        std::lock_guard lk(mtx_);
        isCreatorMode_ = stOpt->isCreatorMode;
        isVolumeMuted_ = stOpt->isVolumeMuted;
        masterVolume_  = stOpt->volumeNormalized;
        lineOut        = config_.general.lineOutSource;
        loMuted        = lineOutMuted_;
        updateHardwareLedsLocked(*stOpt);
        initialHwSynced_ = true;
    }

    // Apply configured Line-Out routing (0x78) + Headphone Creator/Audience bus (bit 2: 0x04=Creator, 0x00=Audience)
    device_.postMixerSwitches(
        hsm::Hsm02MixerSwitch::RoutingMask | hsm::Hsm02MixerSwitch::HeadphonesCreator,
        lineOutSourceToSwitchBit(lineOut) | (isCreatorMode_ ? hsm::Hsm02MixerSwitch::HeadphonesCreator : 0u));
    device_.postMixerMute(hsm::Hsm02MixerChannel::MasterLineOut, loMuted);
    device_.postMixerVolume(hsm::Hsm02MixerChannel::MasterLineOut, loMuted ? 0.0f : 100.0f);
    AudioDspSettings dspSnap;
    {
        std::lock_guard lk(mtx_);
        dspSnap = config_.dsp;
        for (const char* src : kHardwareBusSources) {
            if (auto ch = busMixerChannel(src, true)) {
                device_.postMixerVolume(*ch, applyVolumeCurve(creatorVol_[src], config_.general.volumeCurveGamma) * 100.0f);
                device_.postMixerMute(*ch, creatorSrcMuted_[src]);
            }
            if (auto ch = busMixerChannel(src, false)) {
                device_.postMixerVolume(*ch, applyVolumeCurve(audienceVol_[src], config_.general.volumeCurveGamma) * 100.0f);
                device_.postMixerMute(*ch, audienceSrcMuted_[src]);
            }
        }
    }
    device_.postMicDsp(dspSettingsToProfile(dspSnap));
}

void OpenStreamEngine::executeButtonAction(const ButtonActionConfig& action, std::string_view gesture) {
    if (action.actionId.starts_with("plugin:")) {
        plugins_.triggerButtonAction(action.actionId, gesture, action.params);
        uiPushRequested_.store(true);
        return;
    }
    if (action.actionId == "nav_next") {
        nextPage();
    } else if (action.actionId == "nav_prev") {
        prevPage();
    } else if (action.actionId == "lcd_next_theme") {
        cycleLcdTheme();
    } else if (action.actionId == "lineout_mute") {
        toggleOutputMute("line_out");
    } else if (action.actionId == "output_mute") {
        auto it = action.params.find("target");
        const std::string target = (it != action.params.end() && !it->second.empty()) ? it->second : "line_out";
        if (target == "microphone") {
            auto itB = action.params.find("bus");
            const std::string busMode = (itB != action.params.end() && !itB->second.empty()) ? itB->second : "auto";
            bool curMuted = false;
            {
                std::lock_guard lk(mtx_);
                const bool useCre = (busMode == "creator" || (busMode == "auto" && isCreatorMode_));
                curMuted = useCre ? creatorSrcMuted_["Microphone"] : audienceSrcMuted_["Microphone"];
            }
            setSourceMute("Microphone", !curMuted, busMode);
        } else {
            toggleOutputMute(target);
        }
    } else if (action.actionId == "media_play") {
        MediaController::playPause();
        std::lock_guard lk(mtx_);
        mediaPlayingHint_ = !mediaPlayingHint_;
    } else if (action.actionId == "media_next") {
        MediaController::nextTrack();
    } else if (action.actionId == "media_prev") {
        MediaController::prevTrack();
    } else if (action.actionId == "sys_hotkey") {
        auto it = action.params.find("combo");
        if (it != action.params.end()) SystemMonitor::sendHotkey(it->second);
    } else if (action.actionId == "sys_launch") {
        auto itP = action.params.find("path");
        auto itA = action.params.find("args");
        if (itP != action.params.end()) {
            SystemMonitor::launchApp(itP->second, itA != action.params.end() ? std::string_view(itA->second) : std::string_view{});
        }
    } else if (action.actionId == "sys_audio_device") {
        auto itD = action.params.find("deviceId");
        auto itAlt = action.params.find("altDeviceId");
        SystemMonitor::switchPlaybackDevice(
            itD != action.params.end() ? std::string_view(itD->second) : std::string_view{"cycle"},
            itAlt != action.params.end() ? std::string_view(itAlt->second) : std::string_view{});
    } else if (action.actionId == "sys_multi") {
        auto itS = action.params.find("steps");
        if (itS != action.params.end()) executeMultiAction(itS->second);
    } else if (action.actionId == "mix_preset") {
        auto itSnap = action.params.find("snapshot");
        if (itSnap != action.params.end()) applyMixPreset(itSnap->second);
    } else if (action.actionId == "mic_preset") {
        auto itP = action.params.find("presetId");
        selectMicPreset(itP != action.params.end() ? std::string_view(itP->second) : std::string_view{"next"});
    } else if (action.actionId == "timer_ctrl") {
        auto itA = action.params.find("action");
        controlTimer(itA != action.params.end() ? std::string_view(itA->second) : std::string_view{"toggle"});
    }
    uiPushRequested_.store(true);
}

void OpenStreamEngine::handleHardwareEvent(const hsm::InputEvent& ev, const hsm::Hsm02InputState& st) {
    std::optional<ButtonActionConfig> actionToRun;
    std::string gestureName = "short";
    std::optional<std::tuple<std::string, int, bool, std::map<std::string, std::string>>> pluginEncEvent;
    std::optional<std::pair<std::string, float>> immediateVolWrite;
    std::optional<std::pair<std::string, bool>> immediateMuteWrite;

    {
        std::lock_guard lk(mtx_);
        isCreatorMode_ = st.isCreatorMode;
        isVolumeMuted_ = st.isVolumeMuted;
        masterVolume_  = st.volumeNormalized;
        updateHardwareLedsLocked(st);

        if (config_.pages.empty()) return;
        const auto& page = config_.pages[static_cast<size_t>(config_.activePage)];

        if (ev.type == hsm::InputEvent::Type::EncoderRotated && ev.index < kEncoderCount) {
            const auto now = std::chrono::steady_clock::now();
            const std::string fwSrc = kFirmwareEncoderSources[ev.index];
            if (const auto& enc = page.encoders[ev.index]; enc.has_value()) {
                if (enc->actionId.starts_with("plugin:")) {
                    pluginEncEvent = std::make_tuple(enc->actionId, ev.encoderDelta, false, std::map<std::string, std::string>{{"source", enc->source}});
                    if (targetVol_.contains(fwSrc)) {
                        lastUserEdit_[fwSrc] = now;
                        pendingVolWrite_[fwSrc] = true;
                    }
                } else if (enc->actionId == "bright_ctrl") {
                    const float stepPct = sensitivityToPerTick(config_.general.encoderSensitivity) * 100.0f;
                    const int deltaPct = static_cast<int>(std::lround(static_cast<float>(ev.encoderDelta) * stepPct));
                    const int nextB = std::clamp(config_.general.lcdBrightness + (deltaPct != 0 ? deltaPct : (ev.encoderDelta > 0 ? 1 : -1)), 0, 100);
                    config_.general.lcdBrightness = nextB;
                    if (nextB > 0) prevBrightness_ = nextB;
                    if (targetVol_.contains(fwSrc)) {
                        lastUserEdit_[fwSrc] = now;
                        pendingVolWrite_[fwSrc] = true;
                    }
                    uiPushRequested_.store(true);
                } else if (enc->actionId == "enc_scroll") {
                    const std::string mode = enc->source.empty() ? std::string("scroll") : enc->source;
                    SystemMonitor::sendEncoderInput(mode, ev.encoderDelta);
                    if (targetVol_.contains(fwSrc)) {
                        lastUserEdit_[fwSrc] = now;
                        pendingVolWrite_[fwSrc] = true;
                    }
                } else if (busMixerChannel(enc->source, true).has_value() && enc->actionId != "mix_app") {
                    // Independent Creator / Audience hardware DSP bus mixing!
                    const std::string& busMode = enc->bus.empty() ? std::string("auto") : enc->bus;
                    const bool doCre = (busMode == "creator" || busMode == "both" || (busMode == "auto" && isCreatorMode_));
                    const bool doAud = (busMode == "audience" || busMode == "both" || (busMode == "auto" && !isCreatorMode_));
                    const float step = sensitivityToPerTick(config_.general.encoderSensitivity);
                    const float base = doCre ? creatorVol_[enc->source] : audienceVol_[enc->source];
                    const float next = std::clamp(base + static_cast<float>(ev.encoderDelta) * step, 0.0f, 1.0f);
                    const float nextCurved = applyVolumeCurve(next, config_.general.volumeCurveGamma);

                    if (doCre) {
                        creatorVol_[enc->source] = next;
                        if (auto ch = busMixerChannel(enc->source, true)) device_.postMixerVolume(*ch, nextCurved * 100.0f);
                        if (enc->source != "Microphone") {
                            targetVol_[enc->source] = nextCurved;
                            lastUserEdit_[enc->source] = now;
                            pendingVolWrite_[enc->source] = true;
                            immediateVolWrite = std::make_pair(enc->source, nextCurved);
                        }
                    }
                    if (doAud) {
                        audienceVol_[enc->source] = next;
                        if (auto ch = busMixerChannel(enc->source, false)) device_.postMixerVolume(*ch, nextCurved * 100.0f);
                        if (enc->source == "Microphone") {
                            targetVol_["Microphone"] = nextCurved;
                            lastUserEdit_["Microphone"] = now;
                            pendingVolWrite_["Microphone"] = true;
                            immediateVolWrite = std::make_pair(std::string("Microphone"), nextCurved);
                        }
                    }
                    mixerDirty_.store(true);
                    // Only counter-act firmware UAC2 volume on fwSrc when NOT editing that same playback channel in Creator mode (or Mic in Audience mode)!
                    const bool editingFwPlaybackInCreator = (doCre && enc->source == fwSrc && fwSrc != "Microphone");
                    const bool editingFwMicInAudience     = (doAud && enc->source == "Microphone" && fwSrc == "Microphone");
                    if (targetVol_.contains(fwSrc) && !editingFwPlaybackInCreator && !editingFwMicInAudience) {
                        if (fwSrc == "Microphone") {
                            targetVol_["Microphone"] = applyVolumeCurve(audienceVol_["Microphone"], config_.general.volumeCurveGamma);
                        } else if (creatorVol_.contains(fwSrc)) {
                            targetVol_[fwSrc] = applyVolumeCurve(creatorVol_[fwSrc], config_.general.volumeCurveGamma);
                        }
                        lastUserEdit_[fwSrc] = now;
                        pendingVolWrite_[fwSrc] = true;
                        immediateVolWrite = std::make_pair(fwSrc, targetVol_[fwSrc]);
                    }
                    uiPushRequested_.store(true);
                } else {
                    const float cur = targetVol_.contains(enc->source) ? targetVol_[enc->source] : 0.75f;
                    const float step = sensitivityToPerTick(config_.general.encoderSensitivity);
                    const float next = std::clamp(cur + static_cast<float>(ev.encoderDelta) * step, 0.0f, 1.0f);
                    targetVol_[enc->source] = next;
                    lastUserEdit_[enc->source] = now;
                    pendingVolWrite_[enc->source] = true;

                    if (enc->source != fwSrc && targetVol_.contains(fwSrc)) {
                        lastUserEdit_[fwSrc] = now;
                        pendingVolWrite_[fwSrc] = true;
                    }
                    uiPushRequested_.store(true);
                }
            } else {
                // Unassigned encoder on this page: counter-act Stream 200 XLR firmware UAC2 volume drift
                if (targetVol_.contains(fwSrc)) {
                    lastUserEdit_[fwSrc] = now;
                    pendingVolWrite_[fwSrc] = true;
                    immediateVolWrite = std::make_pair(fwSrc, targetVol_[fwSrc]);
                }
            }
        } else if (ev.type == hsm::InputEvent::Type::EncoderClicked && ev.index < kEncoderCount) {
            const auto now = std::chrono::steady_clock::now();
            const std::string fwSrc = kFirmwareEncoderSources[ev.index];
            if (const auto& enc = page.encoders[ev.index]; enc.has_value() && enc->actionId.starts_with("plugin:")) {
                pluginEncEvent = std::make_tuple(enc->actionId, 0, true, std::map<std::string, std::string>{{"source", enc->source}});
                if (targetMuted_.contains(fwSrc)) {
                    lastMuteEdit_[fwSrc] = now;
                    pendingMuteWrite_[fwSrc] = true;
                }
            } else if (const auto& enc = page.encoders[ev.index]; enc.has_value() && enc->actionId == "bright_ctrl") {
                if (enc->clickAction == "toggle_zero") {
                    if (config_.general.lcdBrightness == 0) {
                        config_.general.lcdBrightness = std::clamp(prevBrightness_, 10, 100);
                    } else {
                        prevBrightness_ = config_.general.lcdBrightness;
                        config_.general.lcdBrightness = 0;
                    }
                } else if (enc->clickAction == "zero_only") {
                    if (config_.general.lcdBrightness > 0) prevBrightness_ = config_.general.lcdBrightness;
                    config_.general.lcdBrightness = 0;
                }
                if (targetMuted_.contains(fwSrc)) {
                    lastMuteEdit_[fwSrc] = now;
                    pendingMuteWrite_[fwSrc] = true;
                }
                uiPushRequested_.store(true);
            } else if (const auto& enc = page.encoders[ev.index]; enc.has_value() && enc->actionId == "enc_scroll") {
                if (!enc->clickAction.empty() && enc->clickAction != "none") {
                    SystemMonitor::sendEncoderClick(enc->clickAction);
                }
                if (targetMuted_.contains(fwSrc)) {
                    lastMuteEdit_[fwSrc] = now;
                    pendingMuteWrite_[fwSrc] = true;
                }
            } else if (const auto& enc = page.encoders[ev.index]; enc.has_value() && enc->clickAction == "mute") {
                if (busMixerChannel(enc->source, true).has_value() && enc->actionId != "mix_app") {
                    const std::string& busMode = enc->bus.empty() ? std::string("auto") : enc->bus;
                    const bool doCre = (busMode == "creator" || busMode == "both" || (busMode == "auto" && isCreatorMode_));
                    const bool doAud = (busMode == "audience" || busMode == "both" || (busMode == "auto" && !isCreatorMode_));
                    const bool curM = doCre ? creatorSrcMuted_[enc->source] : audienceSrcMuted_[enc->source];
                    const bool nextM = !curM;

                    if (doCre) {
                        creatorSrcMuted_[enc->source] = nextM;
                        if (auto ch = busMixerChannel(enc->source, true)) device_.postMixerMute(*ch, nextM);
                        if (enc->source != "Microphone") {
                            targetMuted_[enc->source] = nextM;
                            lastMuteEdit_[enc->source] = now;
                            pendingMuteWrite_[enc->source] = true;
                            immediateMuteWrite = std::make_pair(enc->source, nextM);
                        }
                    }
                    if (doAud) {
                        audienceSrcMuted_[enc->source] = nextM;
                        if (auto ch = busMixerChannel(enc->source, false)) device_.postMixerMute(*ch, nextM);
                        if (enc->source == "Microphone") {
                            targetMuted_["Microphone"] = nextM;
                            lastMuteEdit_["Microphone"] = now;
                            pendingMuteWrite_["Microphone"] = true;
                            immediateMuteWrite = std::make_pair(std::string("Microphone"), nextM);
                        }
                    }
                    mixerDirty_.store(true);
                    // Only counter-act firmware UAC2 mute on fwSrc when NOT toggling that same channel's primary Windows mute!
                    const bool mutingFwPlaybackInCreator = (doCre && enc->source == fwSrc && fwSrc != "Microphone");
                    const bool mutingFwMicInAudience     = (doAud && enc->source == "Microphone" && fwSrc == "Microphone");
                    if (targetMuted_.contains(fwSrc) && !mutingFwPlaybackInCreator && !mutingFwMicInAudience) {
                        targetMuted_[fwSrc] = (fwSrc == "Microphone")
                            ? audienceSrcMuted_["Microphone"]
                            : (creatorSrcMuted_.contains(fwSrc) ? creatorSrcMuted_[fwSrc] : false);
                        lastMuteEdit_[fwSrc] = now;
                        pendingMuteWrite_[fwSrc] = true;
                        immediateMuteWrite = std::make_pair(fwSrc, targetMuted_[fwSrc]);
                    }
                    uiPushRequested_.store(true);
                } else {
                    auto itExt = lastExternalMuteChange_.find(enc->source);
                    const bool firmwareAlreadyToggled = (itExt != lastExternalMuteChange_.end()) &&
                        (std::chrono::duration_cast<std::chrono::milliseconds>(now - itExt->second).count() < kExternalMuteDedupMs);

                    if (firmwareAlreadyToggled) {
                        lastMuteEdit_[enc->source] = now;
                    } else {
                        const bool curMuted = targetMuted_.contains(enc->source) ? targetMuted_[enc->source] : false;
                        targetMuted_[enc->source] = !curMuted;
                        lastMuteEdit_[enc->source] = now;
                        pendingMuteWrite_[enc->source] = true;
                    }

                    if (enc->source != fwSrc && targetMuted_.contains(fwSrc)) {
                        lastMuteEdit_[fwSrc] = now;
                        pendingMuteWrite_[fwSrc] = true;
                    }
                    uiPushRequested_.store(true);
                }
            } else {
                // Unassigned encoder (or clickAction != mute): revert any firmware UAC2 mute toggle on fwSrc
                if (targetMuted_.contains(fwSrc)) {
                    lastMuteEdit_[fwSrc] = now;
                    pendingMuteWrite_[fwSrc] = true;
                }
            }
        } else if (ev.type == hsm::InputEvent::Type::ModeOrMuteChanged) {
            // Switch physical Headphones monitoring bus between Creator (bit 2 = 0x04) and Audience (bit 2 = 0x00)
            device_.postMixerSwitches(
                hsm::Hsm02MixerSwitch::HeadphonesCreator,
                isCreatorMode_ ? hsm::Hsm02MixerSwitch::HeadphonesCreator : 0u);
            uiPushRequested_.store(true);
        } else if (ev.type == hsm::InputEvent::Type::BottomButtonGesture && ev.index < kButtonCount) {
            const auto& slots = page.buttons[ev.index];
            if (ev.gesture == hsm::BottomGesture::ShortPress && slots.shortPress) {
                actionToRun = *slots.shortPress;
                gestureName = "short";
            } else if (ev.gesture == hsm::BottomGesture::LongPress && slots.longPress) {
                actionToRun = *slots.longPress;
                gestureName = "long";
            } else if (ev.gesture == hsm::BottomGesture::DoubleClick && slots.doubleClick) {
                actionToRun = *slots.doubleClick;
                gestureName = "double";
            }
        } else if (ev.type == hsm::InputEvent::Type::SystemButtonPressed && ev.systemButton == hsm::SystemButton::Page) {
            actionToRun = ButtonActionConfig{"nav_next", "Page suiv.", {}};
        }
    }

    if (immediateVolWrite.has_value()) {
        (void)audio_.setSourceVolume(immediateVolWrite->first, immediateVolWrite->second);
    }
    if (immediateMuteWrite.has_value()) {
        (void)audio_.setSourceMute(immediateMuteWrite->first, immediateMuteWrite->second);
    }
    if (pluginEncEvent.has_value()) {
        const auto& [aid, delta, pressed, prms] = *pluginEncEvent;
        plugins_.triggerEncoderEvent(aid, delta, pressed, prms);
        uiPushRequested_.store(true);
    }
    if (actionToRun.has_value()) {
        executeButtonAction(*actionToRun, gestureName);
    }
}

void OpenStreamEngine::renderLoop(std::stop_token stoken) {
    std::vector<uint8_t> frame;
    std::vector<uint8_t> lastSubmittedFrame;
    int tickCounter = 0;
    MediaNowPlaying cachedMedia;
    SystemTelemetry cachedTelemetry;
    auto lastMediaAudioTime = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    auto lastLcdPostTime    = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    auto lastUiPushTime     = std::chrono::steady_clock::now() - std::chrono::seconds(1);

    while (!stoken.stop_requested()) {
        // 1. Ensure initial hardware state (CREATOR/AUDIENCE + volume) is synced BEFORE first LCD frame
        bool readyForLcd = false;
        {
            std::lock_guard lk(mtx_);
            readyForLcd = initialHwSynced_;
        }
        if (!readyForLcd) {
            syncHardwareOnConnect();
            std::lock_guard lk(mtx_);
            readyForLcd = initialHwSynced_;
            if (readyForLcd) lastSubmittedFrame.clear();
        }

        // 2. Flush pending encoder volume writes & idempotent mute writes cleanly on WASAPI loop thread
        std::vector<std::pair<std::string, float>> toApply;
        std::vector<std::pair<std::string, bool>> mutesToApply;
        {
            std::lock_guard lk(mtx_);
            for (auto& [src, dirty] : pendingVolWrite_) {
                if (dirty) {
                    toApply.emplace_back(src, targetVol_[src]);
                    dirty = false;
                }
            }
            for (auto& [src, dirty] : pendingMuteWrite_) {
                if (dirty) {
                    mutesToApply.emplace_back(src, targetMuted_[src]);
                    dirty = false;
                }
            }
        }
        for (const auto& [src, muted] : mutesToApply) {
            (void)audio_.setSourceMute(src, muted);
        }
        for (const auto& [src, vol] : toApply) {
            (void)audio_.setSourceVolume(src, vol);
        }

        // 3. Poll real-time WASAPI meters + periodic media title & real PLAY/PAUSE audio detection
        const auto now = std::chrono::steady_clock::now();
        const auto hwMeters = audio_.pollHardwareMeters();
        std::vector<AudioSourceMeter> appSessions;
        const bool forceAppPoll = appPollRequested_.exchange(false);
        if (forceAppPoll || tickCounter % 15 == 0) {
            cachedTelemetry = sysMon_.pollTelemetry();
            appSessions = audio_.pollAppSessions();
            auto queried = MediaController::queryNowPlaying(false);
            // Determine real PLAY/PAUSE state from actual WASAPI audio peak of the media process!
            bool audioActive = false;
            if (!queried.processExe.empty()) {
                for (const auto& s : appSessions) {
                    std::string idLower = s.id;
                    std::transform(idLower.begin(), idLower.end(), idLower.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (idLower == queried.processExe && s.peak > 0.002f && !s.muted) {
                        audioActive = true;
                        break;
                    }
                }
            } else {
                // Fallback: any render channel other than Mic emitting audio
                for (const auto& m : hwMeters) {
                    if (!m.isCapture && m.peak > 0.002f && !m.muted) {
                        audioActive = true;
                        break;
                    }
                }
            }
            if (audioActive) lastMediaAudioTime = now;
            const bool isActuallyPlaying = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastMediaAudioTime).count() < 1400;
            queried.playing = !queried.title.empty() && queried.title != "Aucun media" && isActuallyPlaying;
            cachedMedia = std::move(queried);
        } else if (!cachedMedia.processExe.empty()) {
            // Fast check: if any render endpoint has sound while media window is open, refresh lastMediaAudioTime
            for (const auto& m : hwMeters) {
                if (!m.isCapture && m.peak > 0.002f && !m.muted) {
                    lastMediaAudioTime = now;
                    cachedMedia.playing = true;
                    break;
                }
            }
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastMediaAudioTime).count() >= 1400) {
                cachedMedia.playing = false;
            }
        }

        // 4. Build live tile data & snapshot
        LiveTileData live;
        PageConfig pageSnap;
        LcdTheme themeSnap;
        std::string lcdFontSnap;
        int activePageSnap = 0;
        int totalPagesSnap = 1;
        int brightSnap = 100;
        StateCallback cbCopy;
        EngineLiveSnapshot snap;

        std::vector<std::pair<std::string, bool>> muteReEnforce;
        {
            std::lock_guard lk(mtx_);
            for (const auto& m : hwMeters) {
                live.audioLevels[m.id] = m.peak;
                auto itEdit = lastUserEdit_.find(m.id);
                const bool recentlyEdited = (itEdit != lastUserEdit_.end()) &&
                    (std::chrono::duration_cast<std::chrono::milliseconds>(now - itEdit->second).count() < kWasapiWriteDebounceMs);
                if (!recentlyEdited) {
                    targetVol_[m.id] = m.volume;
                }
                live.audioVolumes[m.id] = targetVol_[m.id];

                auto itMute = lastMuteEdit_.find(m.id);
                const bool recentlyMuted = (itMute != lastMuteEdit_.end()) &&
                    (std::chrono::duration_cast<std::chrono::milliseconds>(now - itMute->second).count() < kMuteEnforceWindowMs);
                if (recentlyMuted) {
                    const bool desired = targetMuted_[m.id];
                    if (m.muted != desired) {
                        muteReEnforce.emplace_back(m.id, desired);
                    }
                } else {
                    if (targetMuted_.contains(m.id) && targetMuted_[m.id] != m.muted) {
                        lastExternalMuteChange_[m.id] = now;
                        uiPushRequested_.store(true);
                    }
                    targetMuted_[m.id] = m.muted;
                }
                live.audioMuted[m.id] = targetMuted_[m.id];
            }

            // Also sync app session levels/volumes/mutes so mix_app encoders & VU tiles work live!
            const auto& effectiveApps = appSessions.empty() ? lastSnapshot_.appSessions : appSessions;
            for (const auto& s : effectiveApps) {
                for (const std::string& key : {s.id, s.displayName}) {
                    if (key.empty()) continue;
                    live.audioLevels[key] = s.peak;
                    auto itEdit = lastUserEdit_.find(key);
                    const bool recentlyEdited = (itEdit != lastUserEdit_.end()) &&
                        (std::chrono::duration_cast<std::chrono::milliseconds>(now - itEdit->second).count() < kWasapiWriteDebounceMs);
                    if (!recentlyEdited) {
                        targetVol_[key] = s.volume;
                    }
                    live.audioVolumes[key] = targetVol_[key];

                    auto itMute = lastMuteEdit_.find(key);
                    const bool recentlyMuted = (itMute != lastMuteEdit_.end()) &&
                        (std::chrono::duration_cast<std::chrono::milliseconds>(now - itMute->second).count() < kMuteEnforceWindowMs);
                    if (!recentlyMuted) {
                        targetMuted_[key] = s.muted;
                    }
                    live.audioMuted[key] = targetMuted_[key];
                }
            }

            live.isCreatorMode = isCreatorMode_;
            live.lineOutMuted  = lineOutMuted_;
            live.lineOutSource = config_.general.lineOutSource;
            live.lcdBrightness = config_.general.lcdBrightness;
            live.mediaPlaying  = cachedMedia.playing;

            // Expose independent Creator & Audience bus volumes/mutes to LCD & UI
            live.creatorVolumes  = creatorVol_;
            live.creatorMuted    = creatorSrcMuted_;
            live.audienceVolumes = audienceVol_;
            live.audienceMuted   = audienceSrcMuted_;
            for (const char* src : kHardwareBusSources) {
                live.audioVolumes[src] = isCreatorMode_ ? creatorVol_[src] : audienceVol_[src];
                live.audioMuted[src]   = isCreatorMode_ ? creatorSrcMuted_[src] : audienceSrcMuted_[src];
            }
            live.audioMuted["Line-Out"] = lineOutMuted_;
            live.audioMuted["Creator"]  = creatorMuted_;
            live.audioMuted["Audience"] = audienceMuted_;
            live.mediaTitle    = cachedMedia.title;
            live.mediaArtist   = cachedMedia.artist;
            live.telemetry     = cachedTelemetry;
            live.timerRunning  = timerRunning_;
            live.timerElapsedMs = timerAccumMs_ + (timerRunning_
                ? static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - timerStartTime_).count())
                : 0ull);
            live.activeMicPresetName = config_.dsp.presetName.empty() ? config_.dsp.preset : config_.dsp.presetName;
            live.micGateEnabled      = config_.dsp.gateEnabled;
            live.micCompEnabled      = config_.dsp.compEnabled;
            live.micLimiterEnabled   = config_.dsp.limiterEnabled;
            live.pluginTiles         = plugins_.tileStatesSnapshot();

            activePageSnap = config_.activePage;
            totalPagesSnap = static_cast<int>(config_.pages.size());
            if (!config_.pages.empty()) {
                pageSnap = config_.pages[static_cast<size_t>(activePageSnap)];
            }
            themeSnap = getLcdTheme(config_.general.lcdTheme);
            lcdFontSnap = config_.general.lcdFont;
            brightSnap = config_.general.lcdBrightness;

            snap.hardwareConnected = hwConnected_;
            snap.isCreatorMode     = isCreatorMode_;
            snap.isVolumeMuted     = isVolumeMuted_;
            snap.masterVolume      = masterVolume_;
            snap.activePage        = activePageSnap;
            snap.lcdBrightness     = brightSnap;
            snap.lcdTheme          = config_.general.lcdTheme;
            snap.lineOutSource     = config_.general.lineOutSource;
            snap.lineOutMuted      = lineOutMuted_;
            snap.creatorMuted      = creatorMuted_;
            snap.audienceMuted     = audienceMuted_;
            snap.creatorVolumes    = creatorVol_;
            snap.creatorMutes      = creatorSrcMuted_;
            snap.audienceVolumes   = audienceVol_;
            snap.audienceMutes     = audienceSrcMuted_;
            snap.hardwareMeters    = hwMeters;
            snap.appSessions       = appSessions.empty() ? lastSnapshot_.appSessions : appSessions;
            snap.micBands          = audio_.pollMicSpectrum();
            snap.telemetry         = cachedTelemetry;
            snap.timerRunning      = live.timerRunning;
            snap.timerElapsedMs    = live.timerElapsedMs;
            snap.activeMicPresetId   = config_.dsp.preset;
            snap.activeMicPresetName = live.activeMicPresetName;
            snap.micGateEnabled      = live.micGateEnabled;
            snap.micCompEnabled      = live.micCompEnabled;
            snap.micLimiterEnabled   = live.micLimiterEnabled;
            snap.media             = cachedMedia;
            snap.pluginTiles       = live.pluginTiles;
            lastSnapshot_          = snap;
            cbCopy                 = stateCb_;
        }

        if (!muteReEnforce.empty()) {
            for (const auto& [src, desired] : muteReEnforce) {
                (void)audio_.setSourceMute(src, desired);
            }
        }

        // 5. Render 480x272 RGB565 and push to Stream 200 XLR ONLY when dirty (prevents USB saturation/freeze!)
        //    Cap at ~12 FPS (80 ms) so WinUSB polling always has generous headroom.
        //    Note: Always render even if pageSnap.tiles is empty so empty pages clear the LCD properly!
        const auto sinceLcdMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastLcdPostTime).count();
        if (readyForLcd && sinceLcdMs >= 80) {
            compositor_.setFont(lcdFontSnap);
            if (compositor_.renderPage(pageSnap, themeSnap, live, activePageSnap, totalPagesSnap, frame, brightSnap)) {
                const bool dirty = (frame.size() != lastSubmittedFrame.size()) ||
                                   (std::memcmp(frame.data(), lastSubmittedFrame.data(), frame.size()) != 0);
                if (dirty) {
                    device_.postFrameRgb565(frame);
                    lastSubmittedFrame.swap(frame); // zero-copy pointer swap!
                    lastLcdPostTime = now;
                }
            }
        }

        // 6. Push to Desktop UI immediately on hardware interaction (0 ms lag) or at ~8 Hz for smooth VU-meters
        const bool urgentUi = uiPushRequested_.exchange(false);
        const auto sinceUiMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastUiPushTime).count();
        if (cbCopy && (urgentUi || sinceUiMs >= 120)) {
            cbCopy(snap);
            lastUiPushTime = now;
        }

        // 7. Periodically persist Creator/Audience bus volumes & mutes (~every 2s when dirty)
        if (tickCounter % 65 == 0 && mixerDirty_.exchange(false)) {
            AppConfig saveSnap;
            {
                std::lock_guard lk(mtx_);
                config_.mixer.creatorVolumes  = creatorVol_;
                config_.mixer.creatorMutes    = creatorSrcMuted_;
                config_.mixer.audienceVolumes = audienceVol_;
                config_.mixer.audienceMutes   = audienceSrcMuted_;
                saveSnap = config_;
            }
            (void)ConfigStore::save(paths_.configFile, saveSnap);
        }

        ++tickCounter;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
}

} // namespace osc
