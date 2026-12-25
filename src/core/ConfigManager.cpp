#include "core/ConfigManager.hpp"

#include "platform/logging/Logger.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <unistd.h>

namespace titans::core {

namespace {

constexpr const char* kSocketName = "titans-cast-receiver";
constexpr const char* kCertFolder = "/titans-cast-receiver/certs";

// True for a socket path earlier versions wrote by themselves. It names the user
// and session of that time, so it can be wrong on another PC.
bool isGeneratedSocketPath(const std::string& path) {
    const std::string name = kSocketName;
    auto between = [&](const std::string& prefix, const std::string& suffix) {
        if (path.size() <= prefix.size() + suffix.size() || path.compare(0, prefix.size(), prefix) != 0 ||
            path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0) {
            return false;
        }
        return std::all_of(path.begin() + static_cast<std::ptrdiff_t>(prefix.size()),
                           path.end() - static_cast<std::ptrdiff_t>(suffix.size()),
                           [](unsigned char c) { return std::isdigit(c) != 0; });
    };
    return between("/run/user/", "/" + name + ".sock") || between("/tmp/" + name + "-", ".sock");
}

// True for the certificate folder of a home that is not on this PC.
bool isForeignCertDir(const std::string& path) {
    const std::string suffix = std::string("/.config") + kCertFolder;
    if (path.size() <= suffix.size() ||
        path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return false;
    }
    std::error_code ec;
    return !std::filesystem::exists(path.substr(0, path.size() - suffix.size()), ec) && !ec;
}

bool isValidInterfaceName(const std::string& name) {
    if (name.empty() || name.size() > 32) {
        return false;
    }
    if (name == "auto") {
        return true;
    }
    if (name == "lo") {
        return false; // Section 4B: avoid loopback
    }
    return std::all_of(name.begin(), name.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '-' || c == '_' || c == '.';
    });
}

bool containsControlChars(const std::string& text) {
    return std::any_of(text.begin(), text.end(), [](unsigned char c) {
        return c < 0x20 || c == 0x7F;
    });
}

} // namespace

Resolution ReceiverConfig::parsedResolution() const {
    Resolution res{};
    if (!ConfigManager::parseResolutionString(maxResolution, res)) {
        return Resolution{1920, 1080};
    }
    return res;
}

util::Json ReceiverConfig::toJson() const {
    util::Json obj = util::Json::object();
    obj["schema_version"] = schemaVersion;
    obj["receiver_name"] = receiverName;
    obj["device_id"] = deviceId;
    obj["enabled"] = enabled;
    obj["network_interface"] = networkInterface;
    obj["cast_port"] = static_cast<int>(castPort);
    obj["streaming_udp_port"] = static_cast<int>(streamingUdpPort);
    // The defaults depend on the user and session: "" means they are looked up at every start.
    obj["ipc_socket_path"] = ipcSocketPath == ConfigManager::defaultIpcSocketPath() ? "" : ipcSocketPath;
    obj["cert_dir"] = certDir == ConfigManager::defaultCertDir() ? "" : certDir;
    obj["audio_enabled"] = audioEnabled;
    obj["video_enabled"] = videoEnabled;
    obj["audio_device"] = audioDevice;
    obj["display_index"] = displayIndex;
    obj["fullscreen"] = fullscreen;
    obj["max_resolution"] = maxResolution;
    obj["max_frame_rate"] = maxFrameRate;
    obj["hardware_decode"] = hardwareDecode;
    obj["logging_level"] = loggingLevel;
    obj["log_json"] = logJson;
    obj["allow_session_takeover"] = allowSessionTakeover;
    obj["lan_only"] = lanOnly;
    obj["max_connections"] = maxConnections;
    obj["backend"] = backend;
    obj["openscreen_receiver_path"] = openscreenReceiverPath;
    obj["media_player"] = mediaPlayer;
    obj["mpv_path"] = mpvPath;
    obj["dial_enabled"] = dialEnabled;
    obj["dial_port"] = static_cast<int>(dialPort);
    obj["browser_path"] = browserPath;
    return obj;
}

std::string ConfigManager::generateStableDeviceId() {
    // Derive from /etc/machine-id so the id (and therefore how senders
    // remember this receiver) survives restarts. The machine id is hashed so
    // it is never broadcast on the network. Falls back to random.
    std::string machineId;
    for (const char* path : {"/etc/machine-id", "/var/lib/dbus/machine-id"}) {
        std::ifstream in(path);
        if (in && std::getline(in, machineId) && machineId.size() >= 16) break;
        machineId.clear();
    }
    std::uint64_t value = 0;
    if (!machineId.empty()) {
        std::uint64_t hash = 0xcbf29ce484222325ULL; // FNV-1a 64
        for (unsigned char c : std::string("titans-cast-receiver:") + machineId) {
            hash ^= c;
            hash *= 0x100000001b3ULL;
        }
        value = hash;
    } else {
        std::random_device rd;
        value = (static_cast<std::uint64_t>(rd()) << 32) ^ rd();
    }
    char buf[48];
    std::snprintf(buf, sizeof(buf), "titans-%016llx", static_cast<unsigned long long>(value));
    return std::string(buf);
}

std::string ConfigManager::defaultIpcSocketPath() {
    const char* xdgRuntime = std::getenv("XDG_RUNTIME_DIR");
    if (xdgRuntime && xdgRuntime[0] != '\0') {
        std::error_code error;
        if (std::filesystem::is_directory(xdgRuntime, error) && !error &&
            ::access(xdgRuntime, W_OK | X_OK) == 0) {
            return std::string(xdgRuntime) + "/titans-cast-receiver.sock";
        }
    }
    return "/tmp/titans-cast-receiver-" + std::to_string(static_cast<unsigned long>(::getuid())) + ".sock";
}

std::string ConfigManager::defaultCertDir() {
    const char* xdgConfig = std::getenv("XDG_CONFIG_HOME");
    if (xdgConfig && xdgConfig[0] != '\0') {
        return std::string(xdgConfig) + "/titans-cast-receiver/certs";
    }
    const char* home = std::getenv("HOME");
    if (home && home[0] != '\0') {
        return std::string(home) + "/.config/titans-cast-receiver/certs";
    }
    return "/tmp/titans-cast-receiver-certs";
}

ReceiverConfig ConfigManager::defaults() {
    ReceiverConfig cfg;
    cfg.deviceId = generateStableDeviceId();
    cfg.ipcSocketPath = defaultIpcSocketPath();
    cfg.certDir = defaultCertDir();
    return cfg;
}

bool ConfigManager::parseResolutionString(const std::string& text, Resolution& out) {
    const std::size_t xPos = text.find('x');
    if (xPos == std::string::npos || xPos == 0 || xPos + 1 >= text.size()) {
        return false;
    }
    const std::string wStr = text.substr(0, xPos);
    const std::string hStr = text.substr(xPos + 1);
    auto allDigits = [](const std::string& s) {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
    };
    if (!allDigits(wStr) || !allDigits(hStr)) {
        return false;
    }
    try {
        const int w = std::stoi(wStr);
        const int h = std::stoi(hStr);
        if (w < 320 || w > 7680 || h < 240 || h > 4320) {
            return false;
        }
        out.width = w;
        out.height = h;
        return true;
    } catch (...) {
        return false;
    }
}

ConfigValidationResult ConfigManager::validate(const ReceiverConfig& cfg) {
    ConfigValidationResult res;

    if (cfg.schemaVersion != ReceiverConfig::kCurrentSchemaVersion) {
        res.errors.push_back("Unsupported schema_version: " + std::to_string(cfg.schemaVersion));
    }
    if (cfg.receiverName.empty() || cfg.receiverName.size() > 64 || containsControlChars(cfg.receiverName)) {
        res.errors.push_back("receiver_name must be 1..64 printable characters");
    }
    if (cfg.deviceId.empty() || cfg.deviceId.size() > 64 || containsControlChars(cfg.deviceId)) {
        res.errors.push_back("device_id must be 1..64 printable characters");
    }
    if (!isValidInterfaceName(cfg.networkInterface)) {
        res.errors.push_back("network_interface must be 'auto' or a valid non-loopback Linux interface name");
    }
    if (cfg.castPort < 1024) {
        res.errors.push_back("cast_port must be an unprivileged port (>= 1024)");
    }
    if (cfg.streamingUdpPort < 1024 || cfg.streamingUdpPort == cfg.castPort) {
        res.errors.push_back("streaming_udp_port must be >= 1024 and distinct from cast_port");
    }
    if (cfg.ipcSocketPath.empty() || cfg.ipcSocketPath.size() > 104 || containsControlChars(cfg.ipcSocketPath)) {
        res.errors.push_back("ipc_socket_path must be 1..104 printable characters (Unix sockaddr_un limit)");
    }
    if (cfg.certDir.empty() || containsControlChars(cfg.certDir)) {
        res.errors.push_back("cert_dir must be a non-empty valid path");
    }
    if (cfg.displayIndex < 0 || cfg.displayIndex > 16) {
        res.errors.push_back("display_index must be between 0 and 16");
    }
    Resolution parsed{};
    if (!parseResolutionString(cfg.maxResolution, parsed)) {
        res.errors.push_back("max_resolution must be in WxH format within 320x240..7680x4320");
    }
    if (cfg.maxFrameRate < 15 || cfg.maxFrameRate > 120) {
        res.errors.push_back("max_frame_rate must be between 15 and 120");
    }
    if (!platform::parseLogLevel(cfg.loggingLevel).has_value()) {
        res.errors.push_back("logging_level must be one of trace, debug, info, warn, error, fatal");
    }
    if (cfg.maxConnections < 1 || cfg.maxConnections > 16) {
        res.errors.push_back("max_connections must be between 1 and 16");
    }
    if (cfg.backend != "openscreen" && cfg.backend != "native") {
        res.errors.push_back("backend must be 'openscreen' or 'native'");
    }
    if (containsControlChars(cfg.openscreenReceiverPath)) {
        res.errors.push_back("openscreen_receiver_path must not contain control characters");
    }
    if (cfg.mpvPath.empty() || containsControlChars(cfg.mpvPath)) {
        res.errors.push_back("mpv_path must be a program name or path");
    }
    if (cfg.dialPort < 1024 || cfg.dialPort == cfg.castPort) {
        res.errors.push_back("dial_port must be >= 1024 and distinct from cast_port");
    }
    if (cfg.browserPath.empty() || containsControlChars(cfg.browserPath)) {
        res.errors.push_back("browser_path must be a program name or path");
    }
    if (cfg.backend == "native") {
        res.warnings.push_back("backend 'native' is experimental and cannot complete a session with Chrome or Android senders");
    }
    if (!cfg.audioEnabled && !cfg.videoEnabled) {
        res.warnings.push_back("Both audio_enabled and video_enabled are false; receiver will accept control sessions only");
    }

    res.valid = res.errors.empty();
    return res;
}

util::Json ConfigManager::migrateToLatest(const util::Json& input, bool& migrated, std::vector<std::string>& warnings) {
    migrated = false;
    if (!input.isObject()) {
        return input;
    }

    util::Json out = input;
    int version = 0;
    if (const auto* sv = out.find("schema_version"); sv && sv->isInt()) {
        version = static_cast<int>(sv->asInt());
    }

    if (version == 0) {
        migrated = true;
        warnings.push_back("Migrated legacy unversioned configuration (v0 -> v1)");
        out["schema_version"] = ReceiverConfig::kCurrentSchemaVersion;

        // Support legacy key aliases if present in early drafts
        if (!out.contains("receiver_name") && out.contains("friendly_name")) {
            out["receiver_name"] = out["friendly_name"];
        }
        if (!out.contains("logging_level") && out.contains("log_level")) {
            out["logging_level"] = out["log_level"];
        }
    }

    return out;
}

ConfigLoadResult ConfigManager::loadFromJson(const util::Json& rawJson) {
    ConfigLoadResult result;
    if (!rawJson.isObject()) {
        result.errors.push_back("Configuration root must be a JSON object");
        return result;
    }

    const util::Json migratedJson = migrateToLatest(rawJson, result.migrated, result.warnings);
    ReceiverConfig cfg = defaults();

    auto readInt = [&](const char* key, int& target) {
        if (const auto* v = migratedJson.find(key)) {
            if (!v->isInt()) {
                result.errors.push_back(std::string("Field '") + key + "' must be an integer");
            } else {
                target = static_cast<int>(v->asInt());
            }
        }
    };
    auto readUint16 = [&](const char* key, std::uint16_t& target) {
        if (const auto* v = migratedJson.find(key)) {
            if (!v->isInt() || v->asInt() < 0 || v->asInt() > 65535) {
                result.errors.push_back(std::string("Field '") + key + "' must be an integer in 0..65535");
            } else {
                target = static_cast<std::uint16_t>(v->asInt());
            }
        }
    };
    auto readBool = [&](const char* key, bool& target) {
        if (const auto* v = migratedJson.find(key)) {
            if (!v->isBool()) {
                result.errors.push_back(std::string("Field '") + key + "' must be a boolean");
            } else {
                target = v->asBool();
            }
        }
    };
    auto readString = [&](const char* key, std::string& target, bool keepDefaultIfEmpty = false) {
        if (const auto* v = migratedJson.find(key)) {
            if (!v->isString()) {
                result.errors.push_back(std::string("Field '") + key + "' must be a string");
            } else if (!keepDefaultIfEmpty || !v->asString().empty()) {
                target = v->asString();
            }
        }
    };

    readInt("schema_version", cfg.schemaVersion);
    readString("receiver_name", cfg.receiverName);
    readString("device_id", cfg.deviceId, true);
    readBool("enabled", cfg.enabled);
    readString("network_interface", cfg.networkInterface);
    readUint16("cast_port", cfg.castPort);
    readUint16("streaming_udp_port", cfg.streamingUdpPort);
    readString("ipc_socket_path", cfg.ipcSocketPath, true);
    readString("cert_dir", cfg.certDir, true);
    if (isGeneratedSocketPath(cfg.ipcSocketPath)) cfg.ipcSocketPath = defaultIpcSocketPath();
    if (isForeignCertDir(cfg.certDir)) cfg.certDir = defaultCertDir();
    readBool("audio_enabled", cfg.audioEnabled);
    readBool("video_enabled", cfg.videoEnabled);
    readString("audio_device", cfg.audioDevice);
    readInt("display_index", cfg.displayIndex);
    readBool("fullscreen", cfg.fullscreen);
    readString("max_resolution", cfg.maxResolution);
    readInt("max_frame_rate", cfg.maxFrameRate);
    readBool("hardware_decode", cfg.hardwareDecode);
    readString("logging_level", cfg.loggingLevel);
    readBool("log_json", cfg.logJson);
    readBool("allow_session_takeover", cfg.allowSessionTakeover);
    readBool("lan_only", cfg.lanOnly);
    readInt("max_connections", cfg.maxConnections);
    readString("backend", cfg.backend);
    readString("openscreen_receiver_path", cfg.openscreenReceiverPath);
    readBool("media_player", cfg.mediaPlayer);
    readString("mpv_path", cfg.mpvPath);
    readBool("dial_enabled", cfg.dialEnabled);
    readUint16("dial_port", cfg.dialPort);
    readString("browser_path", cfg.browserPath);

    const ConfigValidationResult validation = validate(cfg);
    result.errors.insert(result.errors.end(), validation.errors.begin(), validation.errors.end());
    result.warnings.insert(result.warnings.end(), validation.warnings.begin(), validation.warnings.end());

    if (!result.errors.empty()) {
        return result;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = cfg;
    }
    result.config = std::move(cfg);
    result.ok = true;
    return result;
}

ConfigLoadResult ConfigManager::loadFromFile(const std::filesystem::path& path) {
    ConfigLoadResult result;
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        result.errors.push_back("Failed to open configuration file: " + path.string());
        return result;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();

    std::string parseErr;
    const auto parsed = util::Json::tryParse(oss.str(), &parseErr);
    if (!parsed.has_value()) {
        result.errors.push_back("Invalid JSON in configuration file: " + parseErr);
        return result;
    }

    return loadFromJson(*parsed);
}

bool ConfigManager::saveToFile(const std::filesystem::path& path, std::string* errorOut) const {
    ReceiverConfig snapshot = get();
    try {
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path());
        }
        const std::filesystem::path tmpPath = path.string() + ".tmp." + std::to_string(::getpid());
        {
            std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
            if (!ofs.is_open()) {
                if (errorOut) *errorOut = "Unable to open temp config file for writing: " + tmpPath.string();
                return false;
            }
            ofs << snapshot.toJson().dump(2) << '\n';
            ofs.flush();
            if (!ofs.good()) {
                if (errorOut) *errorOut = "Failed writing temp config file: " + tmpPath.string();
                return false;
            }
        }
        std::filesystem::rename(tmpPath, path);
        return true;
    } catch (const std::exception& ex) {
        if (errorOut) *errorOut = ex.what();
        return false;
    }
}

ReceiverConfig ConfigManager::get() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_;
}

ConfigValidationResult ConfigManager::update(const ReceiverConfig& nextConfig) {
    ConfigValidationResult validation = validate(nextConfig);
    if (!validation.valid) {
        return validation;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = nextConfig;
    return validation;
}

ConfigValidationResult ConfigManager::applyJsonPatch(const util::Json& patch) {
    ConfigValidationResult res;
    if (!patch.isObject()) {
        res.valid = false;
        res.errors.push_back("Configuration patch must be a JSON object");
        return res;
    }

    util::Json merged = get().toJson();
    for (const auto& [key, val] : patch.asObject()) {
        if (key == "schema_version") {
            res.valid = false;
            res.errors.push_back("schema_version cannot be modified via runtime patch");
            return res;
        }
        merged[key] = val;
    }

    ConfigManager staging;
    const ConfigLoadResult staged = staging.loadFromJson(merged);
    if (!staged.ok) {
        res.valid = false;
        res.errors = staged.errors;
        res.warnings = staged.warnings;
        return res;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = staged.config;
    }
    res.valid = true;
    res.warnings = staged.warnings;
    return res;
}

} // namespace titans::core
