#include "platform/process/ProcessManager.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sstream>

extern char** environ;

namespace titans::platform {

namespace {

bool isExecutableFile(const std::string& path) {
    struct stat info {};
    return ::stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) &&
           ::access(path.c_str(), X_OK) == 0;
}

// Closes every descriptor >= first except `keep`. Async-signal-safe: used in
// the child between fork() and exec().
void closeDescriptorsFrom(int first, int keep) noexcept {
#ifdef SYS_close_range
    const unsigned int k = static_cast<unsigned int>(keep);
    const unsigned int f = static_cast<unsigned int>(first);
    bool ok = true;
    if (k > f) ok = ::syscall(SYS_close_range, f, k - 1, 0) == 0;
    if (ok && ::syscall(SYS_close_range, k + 1, ~0U, 0) == 0) return;
#endif
    for (int fd = first; fd < 65536; ++fd) {
        if (fd != keep) ::close(fd);
    }
}

void closeFd(int& fd) noexcept {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

} // namespace

ProcessManager::~ProcessManager() { stop(); }

std::string ProcessManager::findExecutable(const std::string& nameOrPath) {
    if (nameOrPath.empty()) return {};
    if (nameOrPath.find('/') != std::string::npos) {
        return isExecutableFile(nameOrPath) ? nameOrPath : std::string{};
    }
    const char* pathEnv = std::getenv("PATH");
    std::stringstream dirs(pathEnv ? pathEnv : "/usr/local/bin:/usr/bin:/bin");
    std::string dir;
    while (std::getline(dirs, dir, ':')) {
        if (dir.empty()) continue;
        std::string candidate = dir + "/" + nameOrPath;
        if (isExecutableFile(candidate)) return candidate;
    }
    return {};
}

bool ProcessManager::start(ProcessSpec spec, OutputCallback onOutput,
                           ExitCallback onExit, std::string* errorOut) {
    stop();
    const std::string resolved = findExecutable(spec.executable);
    if (resolved.empty()) {
        if (errorOut) *errorOut = "Executable not found: " + spec.executable;
        return false;
    }
    spec.executable = resolved;
    spec_ = std::move(spec);
    onOutput_ = std::move(onOutput);
    onExit_ = std::move(onExit);
    stopRequested_.store(false);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = ProcessStatus{};
        recentRestarts_.clear();
    }

    std::optional<Spawned> first = spawn(errorOut);
    if (!first) return false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.supervising = true;
    }
    supervisor_ = std::thread(&ProcessManager::superviseLoop, this, *first);
    return true;
}

std::optional<ProcessManager::Spawned> ProcessManager::spawn(std::string* errorOut) {
    // Build everything the child needs before fork(): after fork() in a
    // multithreaded process only async-signal-safe calls are allowed.
    std::vector<std::string> argStorage;
    argStorage.push_back(spec_.executable);
    argStorage.insert(argStorage.end(), spec_.arguments.begin(), spec_.arguments.end());
    std::vector<char*> argv;
    for (std::string& arg : argStorage) argv.push_back(arg.data());
    argv.push_back(nullptr);

    std::vector<std::string> envStorage;
    for (char** e = environ; e && *e; ++e) {
        std::string entry(*e);
        const std::string key = entry.substr(0, entry.find('='));
        bool overridden = std::any_of(
            spec_.environment.begin(), spec_.environment.end(),
            [&](const auto& kv) { return kv.first == key; });
        if (!overridden) envStorage.push_back(std::move(entry));
    }
    for (const auto& [key, value] : spec_.environment) {
        envStorage.push_back(key + "=" + value);
    }
    std::vector<char*> envp;
    for (std::string& entry : envStorage) envp.push_back(entry.data());
    envp.push_back(nullptr);

    int outputPipe[2] = {-1, -1};
    int errorPipe[2] = {-1, -1};   // reports exec failure; closed on exec success
    if (::pipe2(outputPipe, O_CLOEXEC) != 0 || ::pipe2(errorPipe, O_CLOEXEC) != 0) {
        const std::string message = std::string("pipe failed: ") + std::strerror(errno);
        closeFd(outputPipe[0]); closeFd(outputPipe[1]);
        closeFd(errorPipe[0]); closeFd(errorPipe[1]);
        if (errorOut) *errorOut = message;
        std::lock_guard<std::mutex> lock(mutex_);
        status_.lastError = message;
        return std::nullopt;
    }

    const pid_t parentPid = ::getpid();
    const char* workDir = spec_.workingDirectory.empty() ? nullptr : spec_.workingDirectory.c_str();
    const pid_t pid = ::fork();
    if (pid < 0) {
        const std::string message = std::string("fork failed: ") + std::strerror(errno);
        closeFd(outputPipe[0]); closeFd(outputPipe[1]);
        closeFd(errorPipe[0]); closeFd(errorPipe[1]);
        if (errorOut) *errorOut = message;
        std::lock_guard<std::mutex> lock(mutex_);
        status_.lastError = message;
        return std::nullopt;
    }
    if (pid == 0) {
        // Child.
        ::setpgid(0, 0);
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (::getppid() != parentPid) ::_exit(127); // parent already gone
        ::dup2(outputPipe[1], STDOUT_FILENO);
        ::dup2(outputPipe[1], STDERR_FILENO);
        int devNull = ::open("/dev/null", O_RDONLY);
        if (devNull >= 0) ::dup2(devNull, STDIN_FILENO);
        // Don't leak any other descriptor (sockets, IPC clients) into the
        // child. errorPipe[1] stays open: it is CLOEXEC and reports exec errors.
        closeDescriptorsFrom(3, errorPipe[1]);
        if (workDir && ::chdir(workDir) != 0) {
            int err = errno;
            (void)!::write(errorPipe[1], &err, sizeof(err));
            ::_exit(127);
        }
        ::execve(argv[0], argv.data(), envp.data());
        int err = errno;
        (void)!::write(errorPipe[1], &err, sizeof(err));
        ::_exit(127);
    }

    // Parent.
    ::setpgid(pid, pid); // also done in the child; avoids a race either way
    closeFd(outputPipe[1]);
    closeFd(errorPipe[1]);
    int childErrno = 0;
    ssize_t n;
    do {
        n = ::read(errorPipe[0], &childErrno, sizeof(childErrno));
    } while (n < 0 && errno == EINTR);
    closeFd(errorPipe[0]);
    if (n == static_cast<ssize_t>(sizeof(childErrno))) {
        ::waitpid(pid, nullptr, 0);
        closeFd(outputPipe[0]);
        const std::string message = "Unable to start " + spec_.executable + ": " +
                                    std::strerror(childErrno);
        if (errorOut) *errorOut = message;
        std::lock_guard<std::mutex> lock(mutex_);
        status_.lastError = message;
        return std::nullopt;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.running = true;
        status_.pid = pid;
        status_.launches += 1;
        if (status_.launches > 1) status_.restarts += 1;
        status_.startedAt = std::chrono::steady_clock::now();
        status_.lastError.clear();
    }
    return Spawned{pid, outputPipe[0]};
}

void ProcessManager::recordExit(int waitStatus) {
    // Caller holds mutex_.
    status_.running = false;
    status_.pid = -1;
    status_.lastExitCode.reset();
    status_.lastSignal.reset();
    if (WIFEXITED(waitStatus)) status_.lastExitCode = WEXITSTATUS(waitStatus);
    else if (WIFSIGNALED(waitStatus)) status_.lastSignal = WTERMSIG(waitStatus);
}

void ProcessManager::pumpUntilExit(Spawned child) {
    std::string pending;
    char buffer[4096];
    auto emitLines = [&](bool flushAll) {
        std::size_t start = 0;
        for (std::size_t nl; (nl = pending.find('\n', start)) != std::string::npos; start = nl + 1) {
            std::string line = pending.substr(start, nl - start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (onOutput_) onOutput_(line);
        }
        pending.erase(0, start);
        if (flushAll && !pending.empty()) {
            if (onOutput_) onOutput_(pending);
            pending.clear();
        }
    };

    while (true) {
        if (child.outputFd >= 0) {
            struct pollfd pfd {};
            pfd.fd = child.outputFd;
            pfd.events = POLLIN;
            int ready = ::poll(&pfd, 1, 200);
            if (ready > 0) {
                ssize_t n = ::read(child.outputFd, buffer, sizeof(buffer));
                if (n > 0) {
                    pending.append(buffer, static_cast<std::size_t>(n));
                    if (pending.size() > 64 * 1024) emitLines(true);
                    else emitLines(false);
                } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
                    closeFd(child.outputFd); // EOF; keep waiting for the exit
                }
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        // Check for exit without reaping, then reap under the lock so stop()
        // can never signal a recycled pid.
        siginfo_t info {};
        info.si_pid = 0;
        if (::waitid(P_PID, static_cast<id_t>(child.pid), &info,
                     WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid == child.pid) {
            // Drain whatever output is left.
            while (child.outputFd >= 0) {
                ssize_t n = ::read(child.outputFd, buffer, sizeof(buffer));
                if (n <= 0) break;
                pending.append(buffer, static_cast<std::size_t>(n));
            }
            emitLines(true);
            closeFd(child.outputFd);
            int waitStatus = 0;
            std::lock_guard<std::mutex> lock(mutex_);
            ::waitpid(child.pid, &waitStatus, 0);
            recordExit(waitStatus);
            wake_.notify_all();
            return;
        }
    }
}

bool ProcessManager::waitBackoff(std::chrono::milliseconds delay) {
    std::unique_lock<std::mutex> lock(mutex_);
    return !wake_.wait_for(lock, delay, [this] { return stopRequested_.load(); });
}

void ProcessManager::superviseLoop(Spawned first) {
    std::optional<Spawned> child = first;
    std::chrono::milliseconds backoff = spec_.initialBackoff;
    while (child) {
        const auto launchedAt = std::chrono::steady_clock::now();
        pumpUntilExit(*child);
        child.reset();

        ProcessStatus snapshot = status();
        if (onExit_) onExit_(snapshot);
        if (stopRequested_.load()) break;

        const bool cleanExit = snapshot.lastExitCode && *snapshot.lastExitCode == 0;
        if (!spec_.restartOnFailure || cleanExit) break;

        // A child that stayed up for a while earns a fresh backoff.
        if (std::chrono::steady_clock::now() - launchedAt > spec_.restartWindow) {
            backoff = spec_.initialBackoff;
        }
        const auto now = std::chrono::steady_clock::now();
        recentRestarts_.erase(
            std::remove_if(recentRestarts_.begin(), recentRestarts_.end(),
                           [&](auto t) { return now - t > spec_.restartWindow; }),
            recentRestarts_.end());
        if (static_cast<int>(recentRestarts_.size()) >= spec_.maxRestarts) {
            std::lock_guard<std::mutex> lock(mutex_);
            status_.gaveUp = true;
            break;
        }
        if (!waitBackoff(backoff)) break;
        backoff = std::min(backoff * 2, spec_.maxBackoff);
        recentRestarts_.push_back(std::chrono::steady_clock::now());

        // Retry spawn failures inside the same budget.
        while (!(child = spawn(nullptr))) {
            if (stopRequested_.load()) break;
            if (static_cast<int>(recentRestarts_.size()) >= spec_.maxRestarts) {
                std::lock_guard<std::mutex> lock(mutex_);
                status_.gaveUp = true;
                break;
            }
            if (!waitBackoff(backoff)) break;
            backoff = std::min(backoff * 2, spec_.maxBackoff);
            recentRestarts_.push_back(std::chrono::steady_clock::now());
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    status_.supervising = false;
    wake_.notify_all();
}

void ProcessManager::terminateChild(std::chrono::milliseconds gracePeriod) noexcept {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!status_.running || status_.pid <= 0) return;
    ::kill(-status_.pid, SIGTERM); // whole process group
    if (wake_.wait_for(lock, gracePeriod, [this] { return !status_.running; })) return;
    if (status_.running && status_.pid > 0) ::kill(-status_.pid, SIGKILL);
    wake_.wait_for(lock, std::chrono::seconds(2), [this] { return !status_.running; });
}

void ProcessManager::stop(std::chrono::milliseconds gracePeriod) noexcept {
    {
        // Set under the lock so a supervisor about to wait can't miss it.
        std::lock_guard<std::mutex> lock(mutex_);
        stopRequested_.store(true);
    }
    wake_.notify_all();
    terminateChild(gracePeriod);
    if (supervisor_.joinable()) supervisor_.join();
}

ProcessStatus ProcessManager::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

bool ProcessManager::isRunning() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_.running;
}

} // namespace titans::platform
