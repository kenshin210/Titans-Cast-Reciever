#pragma once

#include <sys/types.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace titans::platform {

// Describes a child process to supervise.
struct ProcessSpec {
    std::string executable;              // absolute path, or name looked up in PATH
    std::vector<std::string> arguments;  // argv[1..]
    std::vector<std::pair<std::string, std::string>> environment; // added to inherited env
    std::string workingDirectory;        // empty: inherit

    bool restartOnFailure = true;        // restart when the child exits unexpectedly
    int maxRestarts = 5;                 // within restartWindow; then give up
    std::chrono::milliseconds restartWindow{std::chrono::minutes(5)};
    std::chrono::milliseconds initialBackoff{std::chrono::seconds(1)};
    std::chrono::milliseconds maxBackoff{std::chrono::seconds(30)};
};

struct ProcessStatus {
    bool running = false;          // a child is alive right now
    bool supervising = false;      // the supervisor thread is active
    bool gaveUp = false;           // restart budget exhausted
    pid_t pid = -1;
    std::uint64_t launches = 0;    // total successful spawns
    std::uint64_t restarts = 0;    // spawns after the first
    std::optional<int> lastExitCode;   // set when the child exited normally
    std::optional<int> lastSignal;     // set when the child was killed by a signal
    std::string lastError;             // spawn/exec failure text
    std::chrono::steady_clock::time_point startedAt{};
};

// Supervises one child process: spawns it with stdout/stderr captured line by
// line, restarts it with exponential backoff when it dies, and stops it with
// SIGTERM then SIGKILL. The child is placed in its own process group and gets
// SIGTERM if this process dies (PR_SET_PDEATHSIG), so it never outlives us.
class ProcessManager {
public:
    using OutputCallback = std::function<void(const std::string& line)>;
    using ExitCallback = std::function<void(const ProcessStatus& status)>;

    ProcessManager() = default;
    ~ProcessManager();
    ProcessManager(const ProcessManager&) = delete;
    ProcessManager& operator=(const ProcessManager&) = delete;

    // Spawns the first instance synchronously so exec failures are reported
    // here; returns false (with errorOut) if it could not be started.
    bool start(ProcessSpec spec, OutputCallback onOutput = {},
               ExitCallback onExit = {}, std::string* errorOut = nullptr);

    // Stops supervision and terminates the child (SIGTERM, then SIGKILL after
    // gracePeriod). Safe to call repeatedly.
    void stop(std::chrono::milliseconds gracePeriod = std::chrono::seconds(3)) noexcept;

    [[nodiscard]] ProcessStatus status() const;
    [[nodiscard]] bool isRunning() const;

    // Resolves a program name through PATH; returns empty if not executable.
    [[nodiscard]] static std::string findExecutable(const std::string& nameOrPath);

private:
    struct Spawned {
        pid_t pid = -1;
        int outputFd = -1;
    };

    std::optional<Spawned> spawn(std::string* errorOut);
    void superviseLoop(Spawned first);
    // Reads output until EOF or stop; returns once the child has exited.
    void pumpUntilExit(Spawned child);
    void recordExit(int waitStatus);
    bool waitBackoff(std::chrono::milliseconds delay);
    void terminateChild(std::chrono::milliseconds gracePeriod) noexcept;

    ProcessSpec spec_;
    OutputCallback onOutput_;
    ExitCallback onExit_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    ProcessStatus status_;
    std::atomic_bool stopRequested_{false};
    std::thread supervisor_;
    std::vector<std::chrono::steady_clock::time_point> recentRestarts_;
};

} // namespace titans::platform
