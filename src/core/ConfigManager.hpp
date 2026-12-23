#pragma once

#include "utilities/Json.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace titans::core {

struct Resolution {
    int width = 1920;
    int height = 1080;
};

struct ReceiverConfig {
    static constexpr int kCurrentSchemaVersion = 1;

    int schemaVersion = kCurrentSchemaVersion;
    std::string receiverName = "Titans Cast";
    std::string deviceId;
    bool enabled = false;
    std::string networkInterface = "auto";
    std::uint16_t castPort = 8009;
    std::uint16_t streamingUdpPort = 2344;
    std::string ipcSocketPath;
    std::string certDir;
    bool audioEnabled = true;
    bool videoEnabled = true;
    std::string audioDevice = "default";
    int displayIndex = 0;
    bool fullscreen = true;
    std::string maxResolution = "1920x1080";
    int maxFrameRate = 60;
    bool hardwareDecode = true;
    std::string loggingLevel = "info";
    bool logJson = false;
    bool allowSessionTakeover = true;
    bool lanOnly = true;
    int maxConnections = 4;
    // "openscreen": run Google's Open Screen cast_receiver (works with Chrome).
    // "native": Titans' own experimental Cast stack (not sender-compatible yet).
    std::string backend = "openscreen";
    std::string openscreenReceiverPath; // empty: search standard locations
    // Default Media Receiver ("cast this video"): played with mpv.
    bool mediaPlayer = true;
    std::string mpvPath = "mpv";
    // DIAL ("smart TV" launch, SSDP discovery): lets the YouTube phone app
    // open YouTube's TV interface on this PC in Firefox.
    bool dialEnabled = true;
    std::uint16_t dialPort = 56789;
    std::string browserPath = "firefox";

    [[nodiscard]] Resolution parsedResolution() const;
    [[nodiscard]] util::Json toJson() const;
    [[nodiscard]] bool operator==(const ReceiverConfig& other) const = default;
};

struct ConfigValidationResult {
    bool valid = true;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
};

struct ConfigLoadResult {
    bool ok = false;
    bool migrated = false;
    ReceiverConfig config;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
};

class ConfigManager {
public:
    ConfigManager() = default;

    [[nodiscard]] static ReceiverConfig defaults();
    [[nodiscard]] static ConfigValidationResult validate(const ReceiverConfig& cfg);
    [[nodiscard]] static bool parseResolutionString(const std::string& text, Resolution& out);
    [[nodiscard]] static std::string generateStableDeviceId();
    [[nodiscard]] static std::string defaultIpcSocketPath();
    [[nodiscard]] static std::string defaultCertDir();

    ConfigLoadResult loadFromFile(const std::filesystem::path& path);
    ConfigLoadResult loadFromJson(const util::Json& rawJson);
    bool saveToFile(const std::filesystem::path& path, std::string* errorOut = nullptr) const;

    [[nodiscard]] ReceiverConfig get() const;
    ConfigValidationResult update(const ReceiverConfig& nextConfig);
    ConfigValidationResult applyJsonPatch(const util::Json& patch);

private:
    static util::Json migrateToLatest(const util::Json& input, bool& migrated, std::vector<std::string>& warnings);

    mutable std::mutex mutex_;
    ReceiverConfig config_ = defaults();
};

} // namespace titans::core
