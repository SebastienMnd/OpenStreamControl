#pragma once

#include "hsm/mic_dsp.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace osc {

struct HerculesXmlPreset {
    std::string name;
    hsm::MicDspProfile profile;
};

/// Imports Hercules Stream Control XML microphone presets (e.g. "Profil sympa.xml", "AKG P220.xml")
/// into our native MicDspProfile struct for the Stream 200 XLR hardware DSP.
class HerculesXmlPresetImporter {
public:
    static std::optional<HerculesXmlPreset> parseXmlString(std::string_view xml,
                                                           std::string* errorOut = nullptr);

    static std::optional<HerculesXmlPreset> loadFromFile(const std::filesystem::path& filePath,
                                                         std::string* errorOut = nullptr);
};

} // namespace osc
