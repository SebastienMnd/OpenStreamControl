#include "osc/engine.hpp"
#include "hsm/mixer.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <iostream>

namespace osc {

namespace {
constexpr int   kWasapiWriteDebounceMs     = 300; // Prevents WASAPI poll from snapping back during fast turns
constexpr int   kMuteEnforceWindowMs       = 650; // Enforces desired mute state after click/release against UAC2 interrupt
constexpr int   kExternalMuteDedupMs       = 180; // If Stream 200 XLR UAC2 interrupt ALREADY toggled WASAPI <180ms before WinUSB poll, don't double-toggle!

float sensitivityToPerTick(int level1to10) noexcept {
    // Level 3 -> ~0.0025f per raw tick (live-verified sweet spot)
    const int clamped = std::clamp(level1to10, 1, 10);
    return 0.00083f * static_cast<float>(clamped);
}
} // namespace

uint32_t OpenStreamEngine::lineOutSourceToSwitchBit(std::string_view sourceId) noexcept {
    // 4-way one-hot routing mask (bits 3..6 = 0x78 in cmdId=0x04, flags=0x01)
    if (sourceId == "creator")    return 0x00000008u; // bit 3
    if (sourceId == "audience")   return 0x00000010u; // bit 4
    if (sourceId == "microphone") return 0x00000020u; // bit 5
    if (sourceId == "line_in")    return 0x00000040u; // bit 6
    return 0x00000010u; // default: audience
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
        initialHwSynced_ = false;
    }

    if (!audio_.initialize(&err)) {
        if (errorOut) *errorOut = "WASAPI init failed: " + err;
        return false;
    }

    // Seed initial volume & mute cache from WASAPI
    {
        const auto hwMeters = audio_.pollHardwareMeters();
        std::lock_guard lk(mtx_);
        for (const auto& m : hwMeters) {
            targetVol_[m.id]   = m.volume;
            targetMuted_[m.id] = m.muted;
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
    running_.store(true);
    renderThread_ = std::jthread([this](std::stop_token st) { renderLoop(st); });
    return true;
}

void OpenStreamEngine::stop() {
    if (!running_.exchange(false)) return;
    if (renderThread_.joinable()) {
        renderThread_.request_stop();
        renderThread_.join();
    }
    device_.stop();
}

AppConfig OpenStreamEngine::configCopy() const {
    std::lock_guard lk(mtx_);
    return config_;
}

bool OpenStreamEngine::updateConfig(const AppConfig& newConfig, bool persistToDisk) {
    {
        std::lock_guard lk(mtx_);
        config_ = newConfig;
        if (!config_.pages.empty()) {
            config_.activePage = std::clamp(config_.activePage, 0, static_cast<int>(config_.pages.size()) - 1);
        }
    }
    // Apply hardware routing immediately
    device_.postMixerSwitches(hsm::Hsm02MixerSwitch::RoutingMask,
                              lineOutSourceToSwitchBit(newConfig.general.lineOutSource));
    if (persistToDisk) {
        return ConfigStore::save(paths_.configFile, newConfig);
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

void OpenStreamEngine::setLcdBrightness(int percent20to100) {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        config_.general.lcdBrightness = std::clamp(percent20to100, 20, 100);
        snap = config_;
    }
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::setLineOutSource(std::string_view sourceId) {
    AppConfig snap;
    {
        std::lock_guard lk(mtx_);
        config_.general.lineOutSource = std::string(sourceId);
        snap = config_;
    }
    device_.postMixerSwitches(hsm::Hsm02MixerSwitch::RoutingMask, lineOutSourceToSwitchBit(sourceId));
    (void)ConfigStore::save(paths_.configFile, snap);
}

void OpenStreamEngine::applyMicDspProfile(const hsm::MicDspProfile& profile) {
    device_.postMicDsp(profile);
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
    {
        std::lock_guard lk(mtx_);
        isCreatorMode_ = stOpt->isCreatorMode;
        isVolumeMuted_ = stOpt->isVolumeMuted;
        masterVolume_  = stOpt->volumeNormalized;
        lineOut        = config_.general.lineOutSource;
        updateHardwareLedsLocked(*stOpt);
        initialHwSynced_ = true;
    }

    // Apply configured Line-Out routing to the Stream 200 XLR hardware mixer
    device_.postMixerSwitches(hsm::Hsm02MixerSwitch::RoutingMask, lineOutSourceToSwitchBit(lineOut));
}

void OpenStreamEngine::executeButtonAction(const ButtonActionConfig& action) {
    if (action.actionId == "nav_next") {
        nextPage();
    } else if (action.actionId == "nav_prev") {
        prevPage();
    } else if (action.actionId == "media_play") {
        MediaController::playPause();
        std::lock_guard lk(mtx_);
        mediaPlayingHint_ = !mediaPlayingHint_;
    } else if (action.actionId == "media_next") {
        MediaController::nextTrack();
    } else if (action.actionId == "media_prev") {
        MediaController::prevTrack();
    }
}

void OpenStreamEngine::handleHardwareEvent(const hsm::InputEvent& ev, const hsm::Hsm02InputState& st) {
    std::optional<ButtonActionConfig> actionToRun;

    {
        std::lock_guard lk(mtx_);
        isCreatorMode_ = st.isCreatorMode;
        isVolumeMuted_ = st.isVolumeMuted;
        masterVolume_  = st.volumeNormalized;
        updateHardwareLedsLocked(st);

        if (config_.pages.empty()) return;
        const auto& page = config_.pages[static_cast<size_t>(config_.activePage)];

        if (ev.type == hsm::InputEvent::Type::EncoderRotated && ev.index < kEncoderCount) {
            if (const auto& enc = page.encoders[ev.index]; enc.has_value()) {
                const float cur = targetVol_.contains(enc->source) ? targetVol_[enc->source] : 0.75f;
                const float step = sensitivityToPerTick(config_.general.encoderSensitivity);
                const float next = std::clamp(cur + static_cast<float>(ev.encoderDelta) * step, 0.0f, 1.0f);
                targetVol_[enc->source] = next;
                lastUserEdit_[enc->source] = std::chrono::steady_clock::now();
                pendingVolWrite_[enc->source] = true;
            }
        } else if (ev.type == hsm::InputEvent::Type::EncoderClicked && ev.index < kEncoderCount) {
            if (const auto& enc = page.encoders[ev.index]; enc.has_value() && enc->clickAction == "mute") {
                const auto now = std::chrono::steady_clock::now();
                auto itExt = lastExternalMuteChange_.find(enc->source);
                const bool firmwareAlreadyToggled = (itExt != lastExternalMuteChange_.end()) &&
                    (std::chrono::duration_cast<std::chrono::milliseconds>(now - itExt->second).count() < kExternalMuteDedupMs);

                if (firmwareAlreadyToggled) {
                    // Stream 200 XLR UAC2 interrupt beat our WinUSB poll by ~15 ms and already toggled Windows mute:
                    // accept targetMuted_ as-is without toggling it back!
                    lastMuteEdit_[enc->source] = now;
                    if (debugLog_.load()) {
                        std::cout << std::format("[MUTE] E{} ({}) -> {} (synchro firmware UAC2)\n",
                                                 ev.index + 1, enc->source, targetMuted_[enc->source] ? "MUET" : "ACTIF");
                    }
                } else {
                    const bool curMuted = targetMuted_.contains(enc->source) ? targetMuted_[enc->source] : false;
                    targetMuted_[enc->source] = !curMuted;
                    lastMuteEdit_[enc->source] = now;
                    pendingMuteWrite_[enc->source] = true;
                    if (debugLog_.load()) {
                        std::cout << std::format("[MUTE] E{} ({}) -> {}\n",
                                                 ev.index + 1, enc->source, !curMuted ? "MUET" : "ACTIF");
                    }
                }
            }
        } else if (ev.type == hsm::InputEvent::Type::BottomButtonGesture && ev.index < kButtonCount) {
            const auto& slots = page.buttons[ev.index];
            if (ev.gesture == hsm::BottomGesture::ShortPress && slots.shortPress) {
                actionToRun = *slots.shortPress;
            } else if (ev.gesture == hsm::BottomGesture::LongPress && slots.longPress) {
                actionToRun = *slots.longPress;
            } else if (ev.gesture == hsm::BottomGesture::DoubleClick && slots.doubleClick) {
                actionToRun = *slots.doubleClick;
            }
        } else if (ev.type == hsm::InputEvent::Type::SystemButtonPressed && ev.systemButton == hsm::SystemButton::Page) {
            actionToRun = ButtonActionConfig{"nav_next", "Page suiv.", {}};
        }
    }

    if (actionToRun.has_value()) {
        executeButtonAction(*actionToRun);
    }
}

void OpenStreamEngine::renderLoop(std::stop_token stoken) {
    std::vector<uint8_t> frame;
    int tickCounter = 0;
    MediaNowPlaying cachedMedia;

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
            const bool ok = audio_.setSourceMute(src, muted);
            if (debugLog_.load()) {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count() % 100000;
                std::cout << std::format("[{:05d}ms] [WASAPI WRITE] setSourceMute({}, {}) -> ok={}\n",
                                         ms, src, muted ? 1 : 0, ok ? 1 : 0);
            }
        }
        for (const auto& [src, vol] : toApply) {
            (void)audio_.setSourceVolume(src, vol);
        }

        // 3. Poll real-time WASAPI meters + periodic media title (~0.5 Hz so 20 FPS VU-meters never stutter)
        const auto hwMeters = audio_.pollHardwareMeters();
        const auto appSessions = (tickCounter % 40 == 0) ? audio_.pollAppSessions() : std::vector<AudioSourceMeter>{};
        if (tickCounter % 40 == 0) {
            bool hint = true;
            {
                std::lock_guard lk(mtx_);
                hint = mediaPlayingHint_;
            }
            cachedMedia = MediaController::queryNowPlaying(hint);
        }

        // 4. Build live tile data & snapshot
        LiveTileData live;
        PageConfig pageSnap;
        LcdTheme themeSnap;
        int activePageSnap = 0;
        int totalPagesSnap = 1;
        int brightSnap = 100;
        StateCallback cbCopy;
        EngineLiveSnapshot snap;

        const auto now = std::chrono::steady_clock::now();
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

                // Authoritative mute state: during the 450 ms window after an encoder click,
                // re-enforce our desired mute state if the Stream 200 XLR UAC2 interrupt flipped it back.
                auto itMute = lastMuteEdit_.find(m.id);
                const bool recentlyMuted = (itMute != lastMuteEdit_.end()) &&
                    (std::chrono::duration_cast<std::chrono::milliseconds>(now - itMute->second).count() < kMuteEnforceWindowMs);
                if (recentlyMuted) {
                    const bool desired = targetMuted_[m.id];
                    if (m.muted != desired) {
                        muteReEnforce.emplace_back(m.id, desired);
                        if (debugLog_.load()) {
                            const auto ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - itMute->second).count();
                            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                now.time_since_epoch()).count() % 100000;
                            std::cout << std::format("[{:05d}ms] [WASAPI DIFF] {} winMute={} != desired={} (age={}ms) -> re-enforce\n",
                                                     ms, m.id, m.muted ? 1 : 0, desired ? 1 : 0, ageMs);
                        }
                    }
                } else {
                    if (targetMuted_.contains(m.id) && targetMuted_[m.id] != m.muted) {
                        lastExternalMuteChange_[m.id] = now;
                    }
                    targetMuted_[m.id] = m.muted;
                }
                live.audioMuted[m.id] = targetMuted_[m.id];
            }

            live.isCreatorMode = isCreatorMode_;
            live.mediaPlaying  = cachedMedia.playing;
            live.mediaTitle    = cachedMedia.title;
            live.mediaArtist   = cachedMedia.artist;

            activePageSnap = config_.activePage;
            totalPagesSnap = static_cast<int>(config_.pages.size());
            if (!config_.pages.empty()) {
                pageSnap = config_.pages[static_cast<size_t>(activePageSnap)];
            }
            themeSnap = getLcdTheme(config_.general.lcdTheme);
            brightSnap = config_.general.lcdBrightness;

            snap.hardwareConnected = hwConnected_;
            snap.isCreatorMode     = isCreatorMode_;
            snap.isVolumeMuted     = isVolumeMuted_;
            snap.masterVolume      = masterVolume_;
            snap.activePage        = activePageSnap;
            snap.lcdTheme          = config_.general.lcdTheme;
            snap.lineOutSource     = config_.general.lineOutSource;
            snap.hardwareMeters    = hwMeters;
            snap.appSessions       = appSessions.empty() ? lastSnapshot_.appSessions : appSessions;
            snap.media             = cachedMedia;
            lastSnapshot_          = snap;
            cbCopy                 = stateCb_;
        }

        if (!muteReEnforce.empty()) {
            for (const auto& [src, desired] : muteReEnforce) {
                (void)audio_.setSourceMute(src, desired);
            }
        }

        // 5. Render 480x272 RGB565 and push to Stream 200 XLR ONLY once initial hardware sync is done
        if (readyForLcd && !pageSnap.tiles.empty()) {
            if (compositor_.renderPage(pageSnap, themeSnap, live, activePageSnap, totalPagesSnap, frame, brightSnap)) {
                device_.postFrameRgb565(frame);
            }
        }

        if (cbCopy && (tickCounter % 4 == 0)) {
            cbCopy(snap);
        }

        ++tickCounter;
        std::this_thread::sleep_for(std::chrono::milliseconds(50)); // ~20 FPS
    }
}

} // namespace osc
