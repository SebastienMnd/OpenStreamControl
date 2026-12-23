#pragma once

#include "osc/engine.hpp"

#include <functional>
#include <string>
#include <string_view>

namespace osc {

/// JSON-RPC message bridge between OpenStreamEngine (C++20) and the Bento Studio WebView2 UI.
class IpcBridge {
public:
    using AsyncReplyCallback = std::function<void(std::string)>;

    explicit IpcBridge(OpenStreamEngine& engine) noexcept : engine_(engine) {}

    /// Registers a thread-safe callback for asynchronous replies (e.g. GitHub Releases update check/download).
    void setAsyncReplyCallback(AsyncReplyCallback cb) { asyncReply_ = std::move(cb); }

    /// Triggers an asynchronous GitHub Releases update check and posts "updateCheckResult" via asyncReply_.
    void startAsyncUpdateCheck(bool silentStartup = false);

    /// Builds the full initial state payload ("type": "init") containing AppConfig, version, paths and live snapshot.
    std::string buildInitMessage() const;

    /// Builds a compact live telemetry payload ("type": "live") pushed at ~10-20 Hz.
    std::string buildLiveMessage(const EngineLiveSnapshot& snap) const;

    /// Handles an incoming JSON command from the UI. Returns an optional immediate JSON response to post back.
    std::string handleUiMessage(std::string_view jsonMessage);

private:
    OpenStreamEngine& engine_;
    AsyncReplyCallback asyncReply_;
};

} // namespace osc
