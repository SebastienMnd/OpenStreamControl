#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace osc {

/// Parameter schema field declared in a plugin's manifest.json (for dynamic UI forms).
struct PluginFieldSchema {
    std::string key;
    std::string label;
    std::string type = "text"; // "text" | "password" | "number" | "select" | "boolean"
    std::string defaultValue;
    std::string placeholder;
    std::vector<std::string> options; // for "select"
};

/// Action declared by a plugin in manifest.json (usable on buttons and/or encoders).
struct PluginActionDecl {
    std::string id;          // local id, e.g. "refresh" -> full actionId "plugin:<pluginId>:<id>"
    std::string fullId;      // "plugin:<pluginId>:<id>"
    std::string name;
    std::string description;
    std::string target = "button"; // "button" | "encoder" | "both"
    std::vector<std::string> requiresSettings;
    std::vector<PluginFieldSchema> params;
};

/// LCD Widget declared by a plugin in manifest.json (usable on 4x3 tiles).
struct PluginWidgetDecl {
    std::string id;          // local id, e.g. "weather_card" -> full type "plugin:<pluginId>:<id>"
    std::string fullId;      // "plugin:<pluginId>:<id>"
    std::string name;
    std::string description;
    int defaultWidth = 1;
    int defaultHeight = 1;
    int minWidth = 1;
    int minHeight = 1;
    std::vector<std::string> requiresSettings;
    std::vector<PluginFieldSchema> params;
};

/// Parsed manifest.json of a plugin installed on disk.
struct PluginManifest {
    std::string id;          // reverse-DNS unique ID, e.g. "com.osc.weather"
    std::string name;
    std::string version = "1.0.0";
    std::string author;
    std::string description;
    std::string icon;        // short emoji / badge or SVG name
    std::string runtime = "native"; // "native" | "python" | "node" | "powershell"
    std::string entry;       // relative path to executable/script inside plugin folder
    std::string oauthProvider; // optional: "discord" | "twitch" | "spotify" (1-click Worker OAuth)
    std::string oauthLabel;    // optional button label, e.g. "Connecter avec Discord"
    std::filesystem::path directory;
    std::vector<PluginFieldSchema> settingsSchema;
    std::vector<PluginActionDecl> actions;
    std::vector<PluginWidgetDecl> widgets;
};

/// Structured live state pushed by a plugin for a specific LCD tile (via JSON-RPC "osc.tile.update").
struct PluginTileState {
    std::string title;
    std::string value;
    std::string subtitle;
    std::string badge;       // optional top-right status pill, e.g. "OK", "LIVE", "ERR"
    std::string accentHex;   // optional "#RRGGBB"
    float progress = -1.0f;  // < 0 means no bar; 0.0..1.0 draws a sleek bottom progress bar
    std::vector<std::string> lines; // optional multi-line feed (e.g. Twitch live chat)
    uint64_t updatedAtMs = 0;

    bool operator==(const PluginTileState&) const = default;
};

/// Runtime status snapshot of an installed plugin (for UI Settings > Plugins).
struct PluginRuntimeInfo {
    PluginManifest manifest;
    bool enabled = true;
    bool running = false;
    std::string status = "idle"; // "idle" | "running" | "disabled" | "error"
    std::string lastError;
    uint32_t pid = 0;
    uint64_t messagesRx = 0;
    uint64_t messagesTx = 0;
    std::map<std::string, std::string> settings;
};

/// Descriptor of an active tile instance bound to a plugin widget (sent to plugin on init/config change).
struct PluginTileBinding {
    std::string tileUid;
    std::string widgetId; // local id inside plugin
    int width = 1;
    int height = 1;
    std::map<std::string, std::string> params;
};

/// Parses a plugin manifest.json file from disk. Returns nullopt on error.
std::optional<PluginManifest> parsePluginManifest(const std::filesystem::path& manifestPath,
                                                  std::string* errorOut = nullptr);

/// Parses a plugin ID and local member ID from a qualified "plugin:<pluginId>:<memberId>" string.
bool parsePluginQualifiedId(std::string_view fullId,
                            std::string& outPluginId,
                            std::string& outMemberId);

/// Manages discovery, lazy-start lifecycle, and NDJSON JSON-RPC 2.0 stdio communication with plugins.
class PluginManager {
public:
    using TileUpdateCallback = std::function<void(const std::string& tileUid, const PluginTileState& state)>;
    using LogCallback = std::function<void(const std::string& pluginId, const std::string& level, const std::string& msg)>;

    PluginManager();
    ~PluginManager();

    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    /// Configures search directories (e.g. %APPDATA%\OpenStreamControl\plugins and <exeDir>\plugins)
    /// and settings persistence file (%APPDATA%\OpenStreamControl\plugins_state.json).
    void configure(std::vector<std::filesystem::path> searchDirs,
                   std::filesystem::path stateFile);

    void setTileUpdateCallback(TileUpdateCallback cb);
    void setLogCallback(LogCallback cb);

    /// Scans searchDirs for */manifest.json, loads enabled/settings state, and refreshes catalog.
    void discoverPlugins();

    /// Updates the set of active tile bindings and lazy-starts/stops plugins accordingly.
    /// Plugins with at least one active binding (or action usage) are started; unused ones stay idle (0 MB RAM).
    void syncActiveUsage(const std::vector<std::pair<std::string, PluginTileBinding>>& tileBindings,
                         const std::vector<std::string>& referencedPluginIds);

    /// Triggers a plugin button action (lazy-starts the plugin if needed).
    bool triggerButtonAction(std::string_view fullActionId,
                             std::string_view gesture, // "short" | "long" | "double"
                             const std::map<std::string, std::string>& params);

    /// Triggers a plugin encoder rotation or press (lazy-starts the plugin if needed).
    bool triggerEncoderEvent(std::string_view fullActionId,
                             int delta,
                             bool pressed,
                             const std::map<std::string, std::string>& params);

    /// Enables or disables a plugin by ID (stops process immediately if disabled).
    bool setPluginEnabled(std::string_view pluginId, bool enabled);

    /// Updates a plugin's persistent settings and notifies it via JSON-RPC if running.
    bool setPluginSettings(std::string_view pluginId, const std::map<std::string, std::string>& settings);

    /// Stops all running plugin processes cleanly (sends osc.shutdown then terminates).
    void stopAll();

    /// Returns a thread-safe snapshot of all discovered plugins and their runtime status.
    std::vector<PluginRuntimeInfo> listPlugins() const;

    /// Returns a thread-safe snapshot of all current plugin tile states (tileUid -> PluginTileState).
    std::map<std::string, PluginTileState> tileStatesSnapshot() const;

private:
    struct RunningPlugin;

    bool startPluginLocked(const std::string& pluginId);
    void stopPluginLocked(const std::string& pluginId);
    bool sendJsonRpcLocked(RunningPlugin& proc, const std::string& jsonLine);
    void readerLoop(const std::string& pluginId, std::shared_ptr<RunningPlugin> proc);
    void handlePluginMessage(const std::string& pluginId, const std::string& line);
    void loadStateFileLocked();
    void saveStateFileLocked() const;

    mutable std::mutex mtx_;
    std::vector<std::filesystem::path> searchDirs_;
    std::filesystem::path stateFile_;
    TileUpdateCallback tileCb_;
    LogCallback logCb_;

    std::map<std::string, PluginManifest> manifests_;
    std::map<std::string, bool> enabledMap_;
    std::map<std::string, std::map<std::string, std::string>> settingsMap_;
    std::map<std::string, std::vector<PluginTileBinding>> bindingsByPlugin_;
    std::map<std::string, std::shared_ptr<RunningPlugin>> running_;
    std::map<std::string, std::string> lastErrors_;
    std::map<std::string, PluginTileState> tileStates_;
    std::atomic<uint64_t> nextRpcId_{1};
};

} // namespace osc
