#pragma once

#include "hsm/gesture_detector.hpp"
#include "hsm/input_state.hpp"
#include "hsm/mic_dsp.hpp"
#include "hsm/mixer.hpp"
#include "hsm/stream200_xlr.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace osc::hsm {

struct DeviceServiceConfig {
    int pollIntervalMs      = 15;   // ~66 Hz input polling
    int reconnectIntervalMs = 1000; // Hot-plug retry delay when disconnected
    GestureConfig gesture{};
};

struct DeviceServiceStats {
    uint64_t pollsOk           = 0;
    uint64_t framesSent        = 0;
    uint32_t lastFrameMs       = 0;
    uint32_t reconnectCount    = 0;
};

// Thread-safe asynchronous hardware service wrapping Stream200XlrWinUsb.
// Ready for Phase 2 (Tile Compositor + WASAPI + Desktop UI):
//  - Non-blocking posts from any thread (UI, audio, plugins)
//  - Latest-wins coalescing for LCD frames, LEDs, brightness, and Mic DSP (zero lag buildup)
//  - Automatic hot-plug reconnection & state re-sync after USB replug or Windows sleep
class Hsm02DeviceService {
public:
    using EventCallback      = std::function<void(const InputEvent&, const Hsm02InputState&)>;
    using ConnectionCallback = std::function<void(bool connected, const std::string& message)>;

    explicit Hsm02DeviceService(DeviceServiceConfig cfg = {});
    ~Hsm02DeviceService();

    Hsm02DeviceService(const Hsm02DeviceService&) = delete;
    Hsm02DeviceService& operator=(const Hsm02DeviceService&) = delete;

    void setEventCallback(EventCallback cb);
    void setConnectionCallback(ConnectionCallback cb);

    void start();
    void stop();

    [[nodiscard]] bool isRunning() const noexcept { return running_.load(); }
    [[nodiscard]] bool isConnected() const noexcept { return connected_.load(); }
    [[nodiscard]] std::optional<Hsm02InputState> lastInputState() const;
    [[nodiscard]] DeviceServiceStats stats() const;

    // Non-blocking commands (safe to call from any thread)
    void postFrameRgb565(std::vector<uint8_t> rgb565Frame);
    void postLeds(uint32_t mask, uint32_t solidOn, uint32_t blink);
    void postScreenBrightness(uint32_t level);
    void postMicDsp(const MicDspProfile& profile);
    void postMixerVolume(Hsm02MixerChannel ch, float percent0to100);
    void postMixerMute(Hsm02MixerChannel ch, bool muted);
    void postMixerSwitches(uint32_t switchMask, uint32_t switchState);

private:
    struct LedCommand {
        uint32_t mask    = 0;
        uint32_t solidOn = 0;
        uint32_t blink   = 0;
    };

    struct MixerCommand {
        enum class Kind : uint8_t { Volume, Mute, Switches };
        Kind     kind        = Kind::Volume;
        uint8_t  channel     = 0;
        float    percent     = 100.0f;
        bool     muted       = false;
        uint32_t switchMask  = 0;
        uint32_t switchState = 0;
    };

    void workerLoop(std::stop_token stoken);
    void notifyConnection(bool connected, const std::string& msg);
    bool flushPendingCommands(Stream200XlrWinUsb& dev, std::string& outError);

    DeviceServiceConfig cfg_;
    std::jthread worker_;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};

    mutable std::mutex cbMutex_;
    EventCallback eventCb_;
    ConnectionCallback connCb_;

    mutable std::mutex stateMutex_;
    std::optional<Hsm02InputState> lastInput_;
    DeviceServiceStats stats_{};

    // Pending command state (protected by cmdMutex_)
    std::mutex cmdMutex_;
    std::optional<std::vector<uint8_t>> pendingFrame_;
    std::optional<std::vector<uint8_t>> lastSentFrame_; // Re-sent on hot-plug reconnect
    std::optional<LedCommand>           pendingLeds_;
    std::optional<LedCommand>           lastSentLeds_;  // Re-sent on hot-plug reconnect
    std::optional<uint32_t>             pendingBrightness_;
    std::optional<MicDspProfile>        pendingMicDsp_;
    std::deque<MixerCommand>            pendingMixerQueue_;
};

} // namespace osc::hsm
