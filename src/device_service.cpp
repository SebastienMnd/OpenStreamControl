#include "hsm/device_service.hpp"

#include <chrono>
#include <format>

namespace osc::hsm {

Hsm02DeviceService::Hsm02DeviceService(DeviceServiceConfig cfg)
    : cfg_(cfg) {}

Hsm02DeviceService::~Hsm02DeviceService() {
    stop();
}

void Hsm02DeviceService::setEventCallback(EventCallback cb) {
    std::lock_guard<std::mutex> lock(cbMutex_);
    eventCb_ = std::move(cb);
}

void Hsm02DeviceService::setConnectionCallback(ConnectionCallback cb) {
    std::lock_guard<std::mutex> lock(cbMutex_);
    connCb_ = std::move(cb);
}

void Hsm02DeviceService::start() {
    if (running_.exchange(true)) return;
    worker_ = std::jthread([this](std::stop_token st) { workerLoop(st); });
}

void Hsm02DeviceService::stop() {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
    connected_.store(false);
}

std::optional<Hsm02InputState> Hsm02DeviceService::lastInputState() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return lastInput_;
}

DeviceServiceStats Hsm02DeviceService::stats() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return stats_;
}

void Hsm02DeviceService::postFrameRgb565(std::vector<uint8_t> rgb565Frame) {
    if (rgb565Frame.size() != kLcdFrameBytesRgb565) return;
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingFrame_ = std::move(rgb565Frame);
}

void Hsm02DeviceService::postLeds(uint32_t mask, uint32_t solidOn, uint32_t blink) {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingLeds_ = LedCommand{ mask, solidOn, blink };
}

void Hsm02DeviceService::postScreenBrightness(uint32_t level) {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingBrightness_ = level;
}

void Hsm02DeviceService::postMicDsp(const MicDspProfile& profile) {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingMicDsp_ = profile;
}

void Hsm02DeviceService::postMixerVolume(Hsm02MixerChannel ch, float percent0to100) {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingMixerQueue_.push_back(MixerCommand{
        MixerCommand::Kind::Volume, static_cast<uint8_t>(ch), percent0to100, false, 0, 0
    });
}

void Hsm02DeviceService::postMixerMute(Hsm02MixerChannel ch, bool muted) {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingMixerQueue_.push_back(MixerCommand{
        MixerCommand::Kind::Mute, static_cast<uint8_t>(ch), 0.0f, muted, 0, 0
    });
}

void Hsm02DeviceService::postMixerSwitches(uint32_t switchMask, uint32_t switchState) {
    std::lock_guard<std::mutex> lock(cmdMutex_);
    pendingMixerQueue_.push_back(MixerCommand{
        MixerCommand::Kind::Switches, 0, 0.0f, false, switchMask, switchState
    });
}

void Hsm02DeviceService::notifyConnection(bool connected, const std::string& msg) {
    connected_.store(connected);
    ConnectionCallback cb;
    {
        std::lock_guard<std::mutex> lock(cbMutex_);
        cb = connCb_;
    }
    if (cb) cb(connected, msg);
}

bool Hsm02DeviceService::flushPendingCommands(Stream200XlrWinUsb& dev, std::string& outError) {
    std::optional<LedCommand> leds;
    std::optional<uint32_t> brightness;
    std::optional<MicDspProfile> dsp;
    std::optional<std::vector<uint8_t>> frame;
    std::deque<MixerCommand> mixerCmds;

    {
        std::lock_guard<std::mutex> lock(cmdMutex_);
        leds.swap(pendingLeds_);
        brightness.swap(pendingBrightness_);
        dsp.swap(pendingMicDsp_);
        frame.swap(pendingFrame_);
        mixerCmds.swap(pendingMixerQueue_);
    }

    if (leds) {
        if (!dev.setLeds(leds->mask, leds->solidOn, leds->blink, outError)) return false;
        std::lock_guard<std::mutex> lock(cmdMutex_);
        lastSentLeds_ = *leds;
    }

    if (brightness) {
        if (!dev.setScreenBrightness(*brightness, outError)) return false;
    }

    for (const auto& mc : mixerCmds) {
        bool ok = true;
        if (mc.kind == MixerCommand::Kind::Volume) {
            ok = dev.setMixerChannelVolume(mc.channel, mc.percent, outError);
        } else if (mc.kind == MixerCommand::Kind::Mute) {
            ok = dev.setMixerChannelMute(mc.channel, mc.muted, outError);
        } else {
            ok = dev.setMixerSwitches(mc.switchMask, mc.switchState, outError);
        }
        if (!ok) return false;
    }

    if (dsp) {
        if (!applyMicDspProfile(dev, *dsp, outError)) return false;
    }

    if (frame) {
        const auto t0 = std::chrono::steady_clock::now();
        if (!dev.writeFrameRgb565(*frame, outError)) return false;
        const auto ms = static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0
            ).count()
        );
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            stats_.framesSent++;
            stats_.lastFrameMs = ms;
        }
        std::lock_guard<std::mutex> lock(cmdMutex_);
        lastSentFrame_ = std::move(*frame);
    }

    return true;
}

void Hsm02DeviceService::workerLoop(std::stop_token stoken) {
    Stream200XlrWinUsb dev;
    std::vector<uint8_t> rawInput;
    bool everConnected = false;

    while (!stoken.stop_requested()) {
        // ---- 1. Connect / Hot-plug reconnect ----
        if (!dev.isOpen()) {
            std::string err;
            if (!dev.open(err)) {
                if (connected_.load()) {
                    notifyConnection(false, err);
                }
                // Sleep in short slices so stop() returns promptly
                int slept = 0;
                while (slept < cfg_.reconnectIntervalMs && !stoken.stop_requested()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    slept += 50;
                }
                continue;
            }

            if (everConnected) {
                std::lock_guard<std::mutex> lock(stateMutex_);
                stats_.reconnectCount++;
                // Re-queue last LCD frame & LEDs to restore visual state seamlessly after hot-plug
                std::lock_guard<std::mutex> cmdLock(cmdMutex_);
                if (!pendingFrame_ && lastSentFrame_) pendingFrame_ = lastSentFrame_;
                if (!pendingLeds_ && lastSentLeds_)   pendingLeds_  = lastSentLeds_;
            }
            everConnected = true;

            // Disable MCU's internal UI renderer (flags=0x01) so our custom 480x272 RGB565 Tiles stay displayed permanently
            std::string wakeErr;
            (void)dev.enableScreenRefresh(false, wakeErr);

            const auto& info = dev.handshakeInfo();
            notifyConnection(true, std::format("Connecte (Proto v{}.{}, MaxTX={} o)",
                                               info.protocolVersionMajor, info.protocolVersionMinor,
                                               info.maxTxBufferSize));
        }

        // ---- 2. Active real-time polling + command loop ----
        Hsm02InputProcessor processor(cfg_.gesture);
        while (!stoken.stop_requested() && dev.isOpen()) {
            std::string err;
            if (!dev.pollRawInput(rawInput, err)) {
                dev.close();
                notifyConnection(false, "Perte de connexion USB: " + err);
                break;
            }

            if (auto stOpt = decodeHsm02Input(rawInput)) {
                const auto& st = *stOpt;
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    lastInput_ = st;
                    stats_.pollsOk++;
                }

                const auto events = processor.update(st);
                if (!events.empty()) {
                    EventCallback cb;
                    {
                        std::lock_guard<std::mutex> lock(cbMutex_);
                        cb = eventCb_;
                    }
                    if (cb) {
                        for (const auto& ev : events) {
                            cb(ev, st);
                        }
                    }
                }
            }

            if (!flushPendingCommands(dev, err)) {
                dev.close();
                notifyConnection(false, "Erreur envoi USB: " + err);
                break;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(cfg_.pollIntervalMs));
        }
    }

    dev.close();
    if (connected_.load()) {
        notifyConnection(false, "Service arrete");
    }
}

} // namespace osc::hsm
