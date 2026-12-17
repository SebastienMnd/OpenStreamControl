#pragma once

#include <string>

namespace osc {

struct MediaNowPlaying {
    bool playing = false;
    std::string title = "Aucun media";
    std::string artist;
    std::string processExe; // lowercase exe name (e.g. "opera.exe", "spotify.exe") for real WASAPI play/pause detection
};

/// Native Windows media transport controller (Play/Pause, Next, Previous) and active media title reader.
class MediaController {
public:
    static void playPause();
    static void nextTrack();
    static void prevTrack();

    /// Best-effort detection of the currently active media title (Spotify, Opera, Chrome, VLC, etc.).
    static MediaNowPlaying queryNowPlaying(bool fallbackPlayingState = true);
};

} // namespace osc
