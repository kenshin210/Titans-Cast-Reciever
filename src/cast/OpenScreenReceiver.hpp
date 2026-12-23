#pragma once

#include "platform/process/ProcessManager.hpp"
#include "utilities/Json.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace titans::cast {

// How Titans should launch Open Screen's standalone `cast_receiver`.
struct OpenScreenReceiverOptions {
    std::string executable;      // resolved path to cast_receiver
    std::string interfaceName;   // network interface to bind (e.g. wlan0)
    std::string friendlyName = "Titans Cast";
    std::string modelName = "Titans Cast Receiver";
    std::uint16_t port = 8009;
    std::string certificateDirectory; // holds the developer root cert + key
    bool verbose = false;
    // Open Screen's built-in mDNS is a stub in current revisions (it fails
    // with NotImplemented), so Titans advertises the service itself.
    bool disableDiscovery = true;
    // Open Screen derives device certificates that expire 3 days after each
    // launch, so the receiver is restarted after this long, once it is idle.
    std::chrono::minutes rotateAfter{std::chrono::hours(48)};
    std::chrono::seconds rotationCheckInterval{60};
    std::vector<std::pair<std::string, std::string>> environment;
};

enum class OpenScreenState { Stopped, Starting, Ready, Streaming, Failed };
const char* toString(OpenScreenState state) noexcept;

// Runs Open Screen's cast_receiver as a supervised child process and keeps a
// view of its state (from its log output) for IPC/diagnostics.
class OpenScreenReceiver {
public:
    OpenScreenReceiver() = default;
    ~OpenScreenReceiver();
    OpenScreenReceiver(const OpenScreenReceiver&) = delete;
    OpenScreenReceiver& operator=(const OpenScreenReceiver&) = delete;

    // Finds cast_receiver: the configured path if given, else
    // $TITANS_OPENSCREEN_RECEIVER, the install location, next to this
    // executable, the in-tree Open Screen build, then PATH. `searched`
    // receives every location tried (for error messages).
    static std::string locateExecutable(const std::string& configuredPath,
                                        std::vector<std::string>* searched = nullptr);

    bool start(const OpenScreenReceiverOptions& options, std::string* errorOut = nullptr);
    void stop() noexcept;

    [[nodiscard]] bool isRunning() const;
    [[nodiscard]] OpenScreenState state() const;
    [[nodiscard]] std::string developerCertificatePath() const;
    [[nodiscard]] util::Json status() const;
    // Command line to launch Chrome so it trusts this receiver.
    [[nodiscard]] std::string chromeLaunchCommand() const;

    // Exposed for tests: applies one line of receiver output to the state.
    void handleOutputLine(const std::string& line);

private:
    platform::ProcessSpec buildSpec() const;
    void rotationLoop();
    bool restartChild(std::string* errorOut);

    OpenScreenReceiverOptions options_;
    std::string certificatePath_;
    std::string privateKeyPath_;
    std::chrono::system_clock::time_point certificateNotAfter_{};

    platform::ProcessManager process_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    bool active_ = false;
    OpenScreenState state_ = OpenScreenState::Stopped;
    std::uint64_t sessionsStarted_ = 0;
    bool mediaAppActive_ = false;  // the Default Media Receiver app is running
    std::uint64_t rotations_ = 0;
    std::string lastError_;
    std::string lastLogError_; // last [ERROR]/[FATAL] line from the child
    std::deque<std::string> recentLog_;
    std::thread rotationThread_;
};

} // namespace titans::cast
