#include "osc/hercules_xml.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace osc {

namespace {

std::optional<std::string> extractAttr(std::string_view tag, std::string_view attrName) {
    const std::string needle = std::string(attrName) + "=\"";
    auto pos = tag.find(needle);
    if (pos == std::string_view::npos) return std::nullopt;
    pos += needle.size();
    auto end = tag.find('"', pos);
    if (end == std::string_view::npos) return std::nullopt;
    return std::string(tag.substr(pos, end - pos));
}

float parseFloatAttr(std::string_view tag, std::string_view attrName, float fallback) {
    auto s = extractAttr(tag, attrName);
    if (!s || s->empty()) return fallback;
    char* endPtr = nullptr;
    const float v = std::strtof(s->c_str(), &endPtr);
    if (endPtr == s->c_str() || !std::isfinite(v)) return fallback;
    return v;
}

int parseIntAttr(std::string_view tag, std::string_view attrName, int fallback) {
    auto s = extractAttr(tag, attrName);
    if (!s || s->empty()) return fallback;
    char* endPtr = nullptr;
    const long v = std::strtol(s->c_str(), &endPtr, 10);
    if (endPtr == s->c_str()) return fallback;
    return static_cast<int>(v);
}

std::optional<std::string_view> findTag(std::string_view xml, std::string_view tagName, size_t startPos = 0) {
    const std::string open = "<" + std::string(tagName);
    auto pos = xml.find(open, startPos);
    if (pos == std::string_view::npos) return std::nullopt;
    auto end = xml.find('>', pos);
    if (end == std::string_view::npos) return std::nullopt;
    return xml.substr(pos, end - pos + 1);
}

hsm::EqFilterType mapFilterType(int v) {
    switch (v) {
        case 0:  return hsm::EqFilterType::Disabled;
        case 1:  return hsm::EqFilterType::LowCut;
        case 2:  return hsm::EqFilterType::HighCut;
        case 3:  return hsm::EqFilterType::Peak;
        case 4:  return hsm::EqFilterType::LowShelf;
        case 5:  return hsm::EqFilterType::HighShelf;
        default: return hsm::EqFilterType::Peak;
    }
}

} // namespace

std::optional<HerculesXmlPreset> HerculesXmlPresetImporter::parseXmlString(std::string_view xml,
                                                                           std::string* errorOut) {
    auto presetTag = findTag(xml, "Preset");
    if (!presetTag) {
        if (errorOut) *errorOut = "Invalid Hercules XML preset: missing <Preset> root tag";
        return std::nullopt;
    }

    HerculesXmlPreset out;
    out.name = extractAttr(*presetTag, "presetName").value_or("Hercules Preset");
    out.profile = hsm::MicDspProfile::flatDefault();

    if (auto ng = findTag(xml, "noiseGate")) {
        out.profile.noiseGate.thresholdDb = parseFloatAttr(*ng, "thresholdDb", out.profile.noiseGate.thresholdDb);
        out.profile.noiseGate.attackMs    = parseFloatAttr(*ng, "attackTimeMs", out.profile.noiseGate.attackMs);
        out.profile.noiseGate.releaseMs   = parseFloatAttr(*ng, "releaseTimeMs", out.profile.noiseGate.releaseMs);
    }

    if (auto comp = findTag(xml, "compressor")) {
        out.profile.compressor.thresholdDb = parseFloatAttr(*comp, "thresholdDb0", out.profile.compressor.thresholdDb);
        out.profile.compressor.ratio       = parseFloatAttr(*comp, "ratioPercent0", out.profile.compressor.ratio);
        out.profile.compressor.attackMs    = parseFloatAttr(*comp, "attackTimeMs", out.profile.compressor.attackMs);
        out.profile.compressor.releaseMs   = parseFloatAttr(*comp, "releaseTimeMs", out.profile.compressor.releaseMs);
        out.profile.compressor.biasGainDb  = parseFloatAttr(*comp, "biasGainDb", out.profile.compressor.biasGainDb);
    }

    if (auto mg = findTag(xml, "micGain")) {
        out.profile.micGainDb = std::clamp(parseIntAttr(*mg, "gainDB", out.profile.micGainDb), 0, 60);
    }

    if (auto lim = findTag(xml, "limiter")) {
        out.profile.limiter.thresholdDb = parseFloatAttr(*lim, "thresholdDb", out.profile.limiter.thresholdDb);
        out.profile.limiter.attackMs    = parseFloatAttr(*lim, "attackTimeMs", out.profile.limiter.attackMs);
        out.profile.limiter.releaseMs   = parseFloatAttr(*lim, "releaseTimeMs", out.profile.limiter.releaseMs);
    }

    // Parse up to 6 <band .../> tags inside <equalizer>
    size_t cursor = 0;
    int fallbackIdx = 0;
    while (auto bandTag = findTag(xml, "band", cursor)) {
        const size_t pos = static_cast<size_t>(bandTag->data() - xml.data());
        cursor = pos + bandTag->size();

        const int idx = parseIntAttr(*bandTag, "index", fallbackIdx);
        ++fallbackIdx;
        if (idx >= 0 && idx < 6) {
            auto& b = out.profile.eqBands[static_cast<size_t>(idx)];
            b.type        = mapFilterType(parseIntAttr(*bandTag, "filterType", 3));
            b.frequencyHz = parseFloatAttr(*bandTag, "frequency", b.frequencyHz);
            b.q           = parseFloatAttr(*bandTag, "Q", b.q);
            b.gainDb      = parseFloatAttr(*bandTag, "gainDB", b.gainDb);
        }
    }

    return out;
}

std::optional<HerculesXmlPreset> HerculesXmlPresetImporter::loadFromFile(const std::filesystem::path& filePath,
                                                                         std::string* errorOut) {
    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        if (errorOut) *errorOut = "Cannot open XML preset file: " + filePath.string();
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return parseXmlString(ss.str(), errorOut);
}

} // namespace osc
