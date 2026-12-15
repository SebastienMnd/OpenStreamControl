#include "hsm/mic_dsp.hpp"

#include <algorithm>

namespace osc::hsm {

MicDspProfile MicDspProfile::radioVoice() noexcept {
    MicDspProfile p{};
    p.micGainDb              = 24;
    p.phantomPower48V        = true;
    p.noiseGate.thresholdDb  = -47.0f;
    p.noiseGate.attackMs     = 2.0f;
    p.noiseGate.releaseMs    = 80.0f;
    p.compressor.thresholdDb = -26.0f;
    p.compressor.ratio       = 4.0f;
    p.compressor.attackMs    = 5.0f;
    p.compressor.releaseMs   = 60.0f;
    p.compressor.biasGainDb  = 4.0f;
    p.limiter.thresholdDb    = -6.0f;
    p.limiter.attackMs       = 1.0f;
    p.limiter.releaseMs      = 60.0f;
    p.eqBands = {{
        { EqFilterType::LowCut,    80.0f,    0.707f,  0.0f },
        { EqFilterType::Peak,      180.0f,   1.200f,  2.5f },
        { EqFilterType::Peak,      450.0f,   1.600f, -2.5f },
        { EqFilterType::Peak,      2500.0f,  1.414f,  2.0f },
        { EqFilterType::Peak,      5000.0f,  1.414f,  2.5f },
        { EqFilterType::HighShelf, 10000.0f, 0.707f,  1.5f },
    }};
    return p;
}

bool applyMicDspProfile(Stream200XlrWinUsb& dev,
                        const MicDspProfile& profile,
                        std::string& outError) {
    Hsm02MicDspPacket pkt{};
    pkt.micGainDb            = std::clamp(profile.micGainDb, 0, 60);
    pkt.noiseGateThresholdDb = profile.noiseGate.thresholdDb;
    pkt.noiseGateAttackMs    = profile.noiseGate.attackMs;
    pkt.noiseGateReleaseMs   = profile.noiseGate.releaseMs;
    pkt.compThresholdDb      = profile.compressor.thresholdDb;
    pkt.compRatio            = profile.compressor.ratio;
    pkt.compIndex            = profile.compressor.index;
    pkt.compAttackMs         = profile.compressor.attackMs;
    pkt.compReleaseMs        = profile.compressor.releaseMs;
    pkt.compBiasGainDb       = profile.compressor.biasGainDb;
    pkt.phantomPower48V      = profile.phantomPower48V ? 1u : 0u;
    pkt.limiterThresholdDb   = profile.limiter.thresholdDb;
    pkt.limiterAttackMs      = profile.limiter.attackMs;
    pkt.limiterReleaseMs     = profile.limiter.releaseMs;

    for (uint16_t band = 0; band < 6; ++band) {
        pkt.flags         = (band == 0) ? 0x7FFFu : 0x0400u;
        pkt.eqBandIndex   = band;
        pkt.eqFilterType  = static_cast<uint16_t>(profile.eqBands[band].type);
        pkt.eqFrequencyHz = profile.eqBands[band].frequencyHz;
        pkt.eqQ           = profile.eqBands[band].q;
        pkt.eqGainDb      = profile.eqBands[band].gainDb;

        if (!dev.setMicDsp(pkt, outError)) {
            return false;
        }
    }
    return true;
}

} // namespace osc::hsm
