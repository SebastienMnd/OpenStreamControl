#include "osc/wasapi_audio.hpp"

#ifndef _WIN32

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <sstream>

namespace osc {
namespace {

std::string toLower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string runCmdCapture(const std::string& cmd) {
    std::string out;
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) return out;
    char buf[512];
    while (fgets(buf, sizeof(buf), fp)) out += buf;
    pclose(fp);
    return out;
}

constexpr std::array<const char*, 8> kCanonicalHw = {
    "Microphone", "Line-In", "Optique", "System", "Game", "Music", "Chat", "Aux"
};

} // namespace

struct WasapiAudioEngine::Impl {
    mutable std::mutex mtx;
    std::map<std::string, float> volumes;
    std::map<std::string, bool> mutes;

    Impl() {
        for (const char* name : kCanonicalHw) {
            volumes[name] = 0.85f;
            mutes[name] = false;
        }
    }
};

WasapiAudioEngine::WasapiAudioEngine() : impl_(std::make_unique<Impl>()) {}
WasapiAudioEngine::~WasapiAudioEngine() = default;

bool WasapiAudioEngine::initialize(std::string*) {
    refreshEndpoints();
    return true;
}

void WasapiAudioEngine::refreshEndpoints() {
#if defined(__linux__)
    // Query default sink volume via PipeWire/PulseAudio pactl if available
    const std::string volStr = runCmdCapture("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null");
    if (auto pctPos = volStr.find('%'); pctPos != std::string::npos) {
        size_t start = pctPos;
        while (start > 0 && std::isdigit(static_cast<unsigned char>(volStr[start - 1]))) --start;
        try {
            const float v = std::clamp(std::stof(volStr.substr(start, pctPos - start)) / 100.0f, 0.0f, 1.0f);
            std::lock_guard<std::mutex> lk(impl_->mtx);
            impl_->volumes["System"] = v;
        } catch (...) {}
    }
#elif defined(__APPLE__)
    const std::string volStr = runCmdCapture("osascript -e 'output volume of (get volume settings)' 2>/dev/null");
    if (!volStr.empty()) {
        try {
            const float v = std::clamp(std::stof(volStr) / 100.0f, 0.0f, 1.0f);
            std::lock_guard<std::mutex> lk(impl_->mtx);
            impl_->volumes["System"] = v;
        } catch (...) {}
    }
#endif
}

std::vector<AudioSourceMeter> WasapiAudioEngine::pollHardwareMeters() {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    std::vector<AudioSourceMeter> out;
    out.reserve(kCanonicalHw.size());
    for (const char* name : kCanonicalHw) {
        AudioSourceMeter m;
        m.id = name;
        m.displayName = name;
        m.isCapture = (std::string_view(name) == "Microphone" ||
                       std::string_view(name) == "Line-In" ||
                       std::string_view(name) == "Optique");
        m.isApp = false;
        m.volume = impl_->volumes[name];
        m.muted  = impl_->mutes[name];
        out.push_back(std::move(m));
    }
    return out;
}

std::array<float, 6> WasapiAudioEngine::pollMicSpectrum() const {
    return {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
}

std::vector<AudioSourceMeter> WasapiAudioEngine::pollAppSessions() {
    std::vector<AudioSourceMeter> out;
#if defined(__linux__)
    // Parse active PipeWire/PulseAudio sink-inputs for per-app visibility
    const std::string raw = runCmdCapture("pactl list sink-inputs 2>/dev/null");
    if (!raw.empty()) {
        std::istringstream iss(raw);
        std::string line;
        uint32_t curIdx = 0;
        std::string curName;
        bool curMuted = false;
        auto flushApp = [&]() {
            if (curIdx > 0 && !curName.empty()) {
                AudioSourceMeter m;
                m.id = curName;
                m.displayName = curName;
                m.isApp = true;
                m.processId = curIdx;
                m.volume = 1.0f;
                m.muted = curMuted;
                out.push_back(std::move(m));
            }
            curIdx = 0;
            curName.clear();
            curMuted = false;
        };
        while (std::getline(iss, line)) {
            if (line.find("Sink Input #") != std::string::npos) {
                flushApp();
                try { curIdx = static_cast<uint32_t>(std::stoul(line.substr(line.find('#') + 1))); } catch (...) {}
            } else if (line.find("Mute: yes") != std::string::npos) {
                curMuted = true;
            } else if (auto pos = line.find("application.name = \""); pos != std::string::npos) {
                auto end = line.find('"', pos + 20);
                if (end != std::string::npos) curName = line.substr(pos + 20, end - (pos + 20));
            }
        }
        flushApp();
    }
#endif
    return out;
}

bool WasapiAudioEngine::setSourceVolume(std::string_view sourceName, float volume0to1) {
    const float clamped = std::clamp(volume0to1, 0.0f, 1.0f);
    const int pct = static_cast<int>(clamped * 100.0f + 0.5f);
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        impl_->volumes[std::string(sourceName)] = clamped;
    }
#if defined(__linux__)
    if (sourceName == "Microphone") {
        (void)std::system(("pactl set-source-volume @DEFAULT_SOURCE@ " + std::to_string(pct) + "% 2>/dev/null").c_str());
    } else if (sourceName == "System") {
        (void)std::system(("pactl set-sink-volume @DEFAULT_SINK@ " + std::to_string(pct) + "% 2>/dev/null").c_str());
    }
#elif defined(__APPLE__)
    if (sourceName == "Microphone") {
        (void)std::system(("osascript -e 'set volume input volume " + std::to_string(pct) + "' 2>/dev/null").c_str());
    } else if (sourceName == "System") {
        (void)std::system(("osascript -e 'set volume output volume " + std::to_string(pct) + "' 2>/dev/null").c_str());
    }
#endif
    return true;
}

bool WasapiAudioEngine::setSourceMute(std::string_view sourceName, bool muted) {
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        impl_->mutes[std::string(sourceName)] = muted;
    }
#if defined(__linux__)
    if (sourceName == "Microphone") {
        (void)std::system((std::string("pactl set-source-mute @DEFAULT_SOURCE@ ") + (muted ? "1" : "0") + " 2>/dev/null").c_str());
    } else if (sourceName == "System") {
        (void)std::system((std::string("pactl set-sink-mute @DEFAULT_SINK@ ") + (muted ? "1" : "0") + " 2>/dev/null").c_str());
    }
#elif defined(__APPLE__)
    if (sourceName == "System") {
        (void)std::system((std::string("osascript -e 'set volume output muted ") + (muted ? "true" : "false") + "' 2>/dev/null").c_str());
    }
#endif
    return true;
}

bool WasapiAudioEngine::toggleSourceMute(std::string_view sourceName, bool* newMuteState) {
    bool next = false;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        next = !impl_->mutes[std::string(sourceName)];
    }
    setSourceMute(sourceName, next);
    if (newMuteState) *newMuteState = next;
    return true;
}

bool WasapiAudioEngine::setAppRouting(uint32_t, std::string_view, std::string_view) {
    return true;
}

bool WasapiAudioEngine::resetAllAppRoutingAndVolumes() {
    return true;
}

std::string WasapiAudioEngine::canonicalizeEndpointName(std::string_view friendlyName, bool isCapture) {
    const std::string low = toLower(friendlyName);
    if (low.find("mic") != std::string::npos) return "Microphone";
    if (low.find("line-in") != std::string::npos || low.find("line in") != std::string::npos) return "Line-In";
    if (low.find("opt") != std::string::npos) return "Optique";
    if (low.find("chat") != std::string::npos) return "Chat";
    if (low.find("game") != std::string::npos) return "Game";
    if (low.find("music") != std::string::npos) return "Music";
    if (low.find("aux") != std::string::npos) return "Aux";
    if (low.find("system") != std::string::npos) return "System";
    if (low.find("creator") != std::string::npos) return "Creator";
    if (low.find("audience") != std::string::npos) return "Audience";
    return isCapture ? "Microphone" : "System";
}

} // namespace osc

#endif // !_WIN32
