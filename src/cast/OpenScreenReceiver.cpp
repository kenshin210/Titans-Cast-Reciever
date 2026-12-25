#include "cast/OpenScreenReceiver.hpp"

#include "cast/authentication/DeveloperRootCertificate.hpp"
#include "platform/logging/Logger.hpp"

#include <unistd.h>

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <optional>

namespace titans::cast {

namespace {

constexpr std::size_t kRecentLogLines = 100;
constexpr const char* kModule = "openscreen";

// Log lines Open Screen's standalone receiver prints at key moments
// (cast/standalone_receiver/*.cc).
constexpr const char* kReadyMarker = "CastService is running";
constexpr const char* kSessionStartMarker = "Successfully negotiated a session";
constexpr const char* kSessionEndMarker = "Receivers are currently destroying";
// Logged by Titans' Default Media Receiver relay (packaging/openscreen patch).
constexpr const char* kMediaLaunchMarker = "[MediaRelay] launched";
constexpr const char* kMediaStopMarker = "[MediaRelay] stopped";

std::string selfExecutableDir() {
    std::error_code ec;
    auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::string{} : exe.parent_path().string();
}

std::string isoTime(std::chrono::system_clock::time_point tp) {
    const std::time_t t = std::chrono::system_clock::to_time_t(tp);
    std::tm tm {};
    ::gmtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

bool contains(const std::string& haystack, const char* needle) {
    return haystack.find(needle) != std::string::npos;
}

} // namespace

const char* toString(OpenScreenState state) noexcept {
    switch (state) {
        case OpenScreenState::Stopped: return "stopped";
        case OpenScreenState::Starting: return "starting";
        case OpenScreenState::Ready: return "ready";
        case OpenScreenState::Streaming: return "streaming";
        case OpenScreenState::Failed: return "failed";
    }
    return "unknown";
}

OpenScreenReceiver::~OpenScreenReceiver() { stop(); }

std::string OpenScreenReceiver::locateExecutable(const std::string& configuredPath,
                                                 std::vector<std::string>* searched) {
    std::vector<std::string> candidates;
    if (!configuredPath.empty()) {
        // An explicit path is authoritative: don't silently fall back.
        candidates.push_back(configuredPath);
    } else {
        if (const char* env = std::getenv("TITANS_OPENSCREEN_RECEIVER"); env && *env) {
            candidates.emplace_back(env);
        }
#ifdef TITANS_OPENSCREEN_INSTALL_PATH
        candidates.emplace_back(TITANS_OPENSCREEN_INSTALL_PATH);
#endif
        const std::string exeDir = selfExecutableDir();
        if (!exeDir.empty()) {
            candidates.push_back(exeDir + "/../lib/titans-cast-receiver/cast_receiver");
            candidates.push_back(exeDir + "/cast_receiver");
            // The source folder this program was built in, also after it was moved.
            candidates.push_back(exeDir + "/../third_party/openscreen-src/openscreen/out/Release/cast_receiver");
        }
#ifdef TITANS_OPENSCREEN_BUILD_PATH
        candidates.emplace_back(TITANS_OPENSCREEN_BUILD_PATH);
#endif
        candidates.emplace_back("cast_receiver"); // PATH lookup
    }
    for (const std::string& candidate : candidates) {
        if (searched) searched->push_back(candidate);
        std::string resolved = platform::ProcessManager::findExecutable(candidate);
        if (!resolved.empty()) {
            std::error_code ec;
            auto canonical = std::filesystem::canonical(resolved, ec);
            return ec ? resolved : canonical.string();
        }
    }
    return {};
}

platform::ProcessSpec OpenScreenReceiver::buildSpec() const {
    platform::ProcessSpec spec;
    spec.executable = options_.executable;
    spec.arguments = {
        "--developer-certificate=" + certificatePath_,
        "--private-key=" + privateKeyPath_,
        "--friendly-name=" + options_.friendlyName,
        "--model-name=" + options_.modelName,
        "--port=" + std::to_string(options_.port),
    };
    if (options_.verbose) spec.arguments.push_back("--verbose");
    if (options_.disableDiscovery) spec.arguments.push_back("--disable-discovery");
    spec.arguments.push_back(options_.interfaceName);
    spec.environment = options_.environment;
    spec.workingDirectory = options_.certificateDirectory;
    spec.restartOnFailure = true;
    spec.maxRestarts = 5;
    return spec;
}

bool OpenScreenReceiver::restartChild(std::string* errorOut) {
    process_.stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = OpenScreenState::Starting;
        mediaAppActive_ = false;
        lastLogError_.clear();
    }
    return process_.start(
        buildSpec(),
        [this](const std::string& line) { handleOutputLine(line); },
        [this](const platform::ProcessStatus& status) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!active_) return;
            state_ = OpenScreenState::Starting; // supervisor may relaunch it
            mediaAppActive_ = false;
            std::string reason = status.lastExitCode
                ? "exit code " + std::to_string(*status.lastExitCode)
                : status.lastSignal ? "signal " + std::to_string(*status.lastSignal)
                                    : "unknown reason";
            lastError_ = "cast_receiver exited (" + reason + ")";
            if (!lastLogError_.empty()) lastError_ += ": " + lastLogError_;
            platform::Logger::instance().warn(kModule, lastError_);
        },
        errorOut);
}

bool OpenScreenReceiver::start(const OpenScreenReceiverOptions& options, std::string* errorOut) {
    stop();
    auto fail = [&](const std::string& message) {
        std::lock_guard<std::mutex> lock(mutex_);
        lastError_ = message;
        state_ = OpenScreenState::Failed;
        if (errorOut) *errorOut = message;
        return false;
    };
    if (options.executable.empty()) return fail("Open Screen cast_receiver path is empty");
    if (options.interfaceName.empty()) return fail("No usable network interface for cast_receiver");
    if (options.certificateDirectory.empty()) return fail("No certificate directory configured");

    DeveloperRootCertificateManager certs(options.certificateDirectory);
    std::string certError;
    auto root = certs.ensure(&certError);
    if (!root) return fail(certError);
    if (root->regenerated) {
        platform::Logger::instance().info(
            kModule, "Generated new Cast developer root certificate; restart Chrome with it",
            {{"certificate", root->certificatePath}, {"expires", isoTime(root->notAfter)}});
    }

    options_ = options;
    certificatePath_ = root->certificatePath;
    privateKeyPath_ = root->privateKeyPath;
    certificateNotAfter_ = root->notAfter;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        active_ = true;
        lastError_.clear();
        recentLog_.clear();
    }

    std::string spawnError;
    if (!restartChild(&spawnError)) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active_ = false;
        }
        return fail(spawnError);
    }
    rotationThread_ = std::thread(&OpenScreenReceiver::rotationLoop, this);
    platform::Logger::instance().info(
        kModule, "Started Open Screen cast_receiver",
        {{"executable", options_.executable},
         {"interface", options_.interfaceName},
         {"port", std::to_string(options_.port)}});
    return true;
}

void OpenScreenReceiver::stop() noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!active_ && !rotationThread_.joinable()) return;
        active_ = false;
    }
    wake_.notify_all();
    if (rotationThread_.joinable()) rotationThread_.join();
    process_.stop();
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = OpenScreenState::Stopped;
}

void OpenScreenReceiver::rotationLoop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (active_) {
        wake_.wait_for(lock, options_.rotationCheckInterval, [this] { return !active_; });
        if (!active_) break;
        const platform::ProcessStatus ps = process_.status();
        const bool idle = state_ == OpenScreenState::Ready && !mediaAppActive_;
        const bool old = ps.running &&
                         std::chrono::steady_clock::now() - ps.startedAt >= options_.rotateAfter;
        if (!(idle && old)) continue;

        lock.unlock();
        platform::Logger::instance().info(
            kModule, "Restarting idle cast_receiver to refresh its device certificates");
        // Renew the root too if it is getting close to expiry.
        DeveloperRootCertificateManager certs(options_.certificateDirectory);
        std::string error;
        std::optional<std::chrono::system_clock::time_point> renewedNotAfter;
        if (auto root = certs.ensure(&error)) {
            renewedNotAfter = root->notAfter;
            if (root->regenerated) {
                platform::Logger::instance().warn(
                    kModule, "Cast developer root certificate was renewed; restart Chrome with it",
                    {{"certificate", root->certificatePath}});
            }
        }
        const bool restarted = restartChild(&error);
        lock.lock();
        if (renewedNotAfter) certificateNotAfter_ = *renewedNotAfter;
        ++rotations_;
        if (!restarted) {
            lastError_ = error;
            state_ = OpenScreenState::Failed;
        }
    }
}

void OpenScreenReceiver::handleOutputLine(const std::string& line) {
    platform::LogLevel level = platform::LogLevel::Debug;
    if (line.rfind("[WARN", 0) == 0) level = platform::LogLevel::Warn;
    else if (line.rfind("[ERROR", 0) == 0 || line.rfind("[FATAL", 0) == 0) level = platform::LogLevel::Error;
    else if (line.rfind("[INFO", 0) == 0) level = platform::LogLevel::Info;
    platform::Logger::instance().log(level, kModule, line);

    std::lock_guard<std::mutex> lock(mutex_);
    recentLog_.push_back(line);
    while (recentLog_.size() > kRecentLogLines) recentLog_.pop_front();
    if (contains(line, kReadyMarker)) {
        state_ = OpenScreenState::Ready;
    } else if (contains(line, kSessionStartMarker)) {
        state_ = OpenScreenState::Streaming;
        ++sessionsStarted_;
    } else if (contains(line, kSessionEndMarker)) {
        if (state_ == OpenScreenState::Streaming) state_ = OpenScreenState::Ready;
    } else if (contains(line, kMediaLaunchMarker)) {
        mediaAppActive_ = true;
    } else if (contains(line, kMediaStopMarker)) {
        mediaAppActive_ = false;
    }
    if (level == platform::LogLevel::Error) {
        lastLogError_ = line;
        lastError_ = line;
    }
}

bool OpenScreenReceiver::isRunning() const { return process_.isRunning(); }

OpenScreenState OpenScreenReceiver::state() const {
    const platform::ProcessStatus ps = process_.status();
    std::lock_guard<std::mutex> lock(mutex_);
    // The supervisor gave up (or the child exited cleanly) while we still
    // want it running.
    if (active_ && !ps.supervising) return OpenScreenState::Failed;
    return state_;
}

std::string OpenScreenReceiver::developerCertificatePath() const { return certificatePath_; }

std::string OpenScreenReceiver::chromeLaunchCommand() const {
    if (certificatePath_.empty()) return {};
    return "google-chrome-stable --cast-developer-certificate-path=" + certificatePath_;
}

util::Json OpenScreenReceiver::status() const {
    const platform::ProcessStatus ps = process_.status();
    const OpenScreenState currentState = state();
    util::Json out = util::Json::object();
    out["state"] = toString(currentState);
    out["executable"] = options_.executable;
    out["interface"] = options_.interfaceName;
    out["pid"] = static_cast<std::int64_t>(ps.pid);
    out["launches"] = static_cast<std::int64_t>(ps.launches);
    out["restarts"] = static_cast<std::int64_t>(ps.restarts);
    if (ps.running) {
        out["uptimeSeconds"] = static_cast<std::int64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - ps.startedAt).count());
    }
    out["developerCertificate"] = certificatePath_;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!certificatePath_.empty()) {
        out["developerCertificateExpires"] = isoTime(certificateNotAfter_);
        out["chromeLaunchCommand"] = chromeLaunchCommand();
    }
    out["sessionsStarted"] = static_cast<std::int64_t>(sessionsStarted_);
    out["mediaAppActive"] = mediaAppActive_;
    out["rotations"] = static_cast<std::int64_t>(rotations_);
    if (!lastError_.empty()) out["lastError"] = lastError_;
    else if (!ps.lastError.empty()) out["lastError"] = ps.lastError;
    util::Json log = util::Json::array();
    const std::size_t from = recentLog_.size() > 20 ? recentLog_.size() - 20 : 0;
    for (std::size_t i = from; i < recentLog_.size(); ++i) log.pushBack(recentLog_[i]);
    out["recentLog"] = log;
    return out;
}

} // namespace titans::cast
