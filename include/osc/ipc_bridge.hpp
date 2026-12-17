#pragma once

#include "osc/engine.hpp"

#include <string>
#include <string_view>

namespace osc {

/// JSON-RPC message bridge between OpenStreamEngine (C++20) and the Bento Studio WebView2 UI.
class IpcBridge {
public:
    explicit IpcBridge(OpenStreamEngine& engine) noexcept : engine_(engine) {}

    /// Builds the full initial state payload ("type": "init") containing AppConfig, version, paths and live snapshot.
    std::string buildInitMessage() const;

    /// Builds a compact live telemetry payload ("type": "live") pushed at ~10-20 Hz.
    std::string buildLiveMessage(const EngineLiveSnapshot& snap) const;

    /// Handles an incoming JSON command from the UI. Returns an optional immediate JSON response to post back.
    std::string handleUiMessage(std::string_view jsonMessage);

private:
    OpenStreamEngine& engine_;
};

} // namespace osc
