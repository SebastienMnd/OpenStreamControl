#pragma once

#include "hsm/stream200_xlr.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace osc::hsm {

enum class EqFilterType : uint16_t {
    Disabled  = 0,
    LowCut    = 1,
    HighCut   = 2,
    Peak      = 3,
    LowShelf  = 4,
    HighShelf = 5,
};

struct EqBandConfig {
    EqFilterType type        = EqFilterType::Peak;
    float        frequencyHz = 1000.0f;
    float        q           = 1.4142f;
    float        gainDb      = 0.0f;
};

struct NoiseGateConfig {
    float thresholdDb = -100.0f; // -100 dB = effectively off
    float attackMs    = 1.0f;
    float releaseMs   = 10.0f;
};

struct CompressorConfig {
    float    thresholdDb = 0.0f;
    float    ratio       = 1.0f; // 1.0 = no compression
    uint16_t index       = 1;
    float    attackMs    = 2.0f;
    float    releaseMs   = 12.0f;
    float    biasGainDb  = 0.0f;
};

struct LimiterConfig {
    float thresholdDb = -6.0f;
    float attackMs    = 1.0f;
    float releaseMs   = 60.0f;
};

struct MicDspProfile {
    int32_t  micGainDb       = 10;    // 0..60 dB
    bool     phantomPower48V = false; // +48V condenser mic power
    NoiseGateConfig  noiseGate{};
    CompressorConfig compressor{};
    LimiterConfig    limiter{};
    std::array<EqBandConfig, 6> eqBands{{
        { EqFilterType::LowCut,    80.0f,    0.707f,  0.0f },
        { EqFilterType::Peak,      200.0f,   1.4142f, 0.0f },
        { EqFilterType::Peak,      500.0f,   1.4142f, 0.0f },
        { EqFilterType::Peak,      1500.0f,  1.4142f, 0.0f },
        { EqFilterType::Peak,      4000.0f,  1.4142f, 0.0f },
        { EqFilterType::HighShelf, 10000.0f, 0.707f,  0.0f },
    }};

    [[nodiscard]] static MicDspProfile flatDefault() noexcept { return MicDspProfile{}; }
    [[nodiscard]] static MicDspProfile radioVoice() noexcept;
};

// Sends the complete 6-packet DSP sequence (band 0 with flags=0x7FFF, bands 1..5 with flags=0x0400)
bool applyMicDspProfile(Stream200XlrWinUsb& dev,
                        const MicDspProfile& profile,
                        std::string& outError);

} // namespace osc::hsm
