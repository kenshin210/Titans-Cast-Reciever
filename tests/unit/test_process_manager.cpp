#include "platform/process/ProcessManager.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using titans::platform::ProcessManager;
using titans::platform::ProcessSpec;
using namespace std::chrono_literals;

namespace {

template <typename Pred>
bool waitFor(Pred pred, std::chrono::milliseconds timeout = 5s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return pred();
}

ProcessSpec shell(const std::string& script) {
    ProcessSpec spec;
    spec.executable = "sh";
    spec.arguments = {"-c", script};
    spec.initialBackoff = 20ms;
    spec.maxBackoff = 40ms;
    return spec;
}

void testFindExecutable() {
    assert(!ProcessManager::findExecutable("sh").empty());
    assert(ProcessManager::findExecutable("definitely-not-a-real-program-xyz").empty());
    assert(ProcessManager::findExecutable("/nonexistent/path/prog").empty());
    std::cout << "  findExecutable ok\n";
}

void testOutputAndCleanExit() {
    ProcessManager manager;
    std::mutex m;
    std::vector<std::string> lines;
    ProcessSpec spec = shell("echo hello; echo \"$TITANS_TEST_VAR\" 1>&2; printf tail");
    spec.environment = {{"TITANS_TEST_VAR", "from-env"}};
    std::string error;
    assert(manager.start(spec, [&](const std::string& line) {
        std::lock_guard<std::mutex> lock(m);
        lines.push_back(line);
    }, {}, &error));
    assert(waitFor([&] { return !manager.status().supervising; }));
    auto status = manager.status();
    assert(!status.running);
    assert(status.lastExitCode && *status.lastExitCode == 0);
    assert(status.launches == 1 && status.restarts == 0); // clean exit: no restart
    std::lock_guard<std::mutex> lock(m);
    assert(lines.size() == 3);
    assert(lines[0] == "hello");
    assert(lines[1] == "from-env");
    assert(lines[2] == "tail"); // unterminated final line is flushed
    std::cout << "  output capture + clean exit ok\n";
}

void testMissingExecutable() {
    ProcessManager manager;
    ProcessSpec spec;
    spec.executable = "definitely-not-a-real-program-xyz";
    std::string error;
    assert(!manager.start(spec, {}, {}, &error));
    assert(!error.empty());
    assert(!manager.isRunning());
    std::cout << "  missing executable reported ok\n";
}

void testRestartBudget() {
    ProcessManager manager;
    ProcessSpec spec = shell("exit 3");
    spec.maxRestarts = 2;
    std::string error;
    assert(manager.start(spec, {}, {}, &error));
    assert(waitFor([&] { return !manager.status().supervising; }));
    auto status = manager.status();
    assert(status.gaveUp);
    assert(status.launches == 3);   // first launch + 2 restarts
    assert(status.restarts == 2);
    assert(status.lastExitCode && *status.lastExitCode == 3);
    std::cout << "  restart with backoff + give-up ok\n";
}

void testStopTerminatesLongRunningChild() {
    ProcessManager manager;
    std::string error;
    assert(manager.start(shell("sleep 30"), {}, {}, &error));
    assert(manager.isRunning());
    const pid_t pid = manager.status().pid;
    assert(pid > 0);
    const auto t0 = std::chrono::steady_clock::now();
    manager.stop(2s);
    assert(std::chrono::steady_clock::now() - t0 < 2500ms);
    auto status = manager.status();
    assert(!status.running && !status.supervising);
    assert(status.lastSignal.has_value());
    assert(status.launches == 1); // stop must not trigger a restart
    std::cout << "  stop terminates child ok\n";
}

void testSigkillFallback() {
    ProcessManager manager;
    std::string error;
    // Ignores SIGTERM, so stop() must escalate to SIGKILL.
    assert(manager.start(shell("trap '' TERM; echo ready; while :; do sleep 0.05; done"),
                         {}, {}, &error));
    std::this_thread::sleep_for(150ms);
    manager.stop(200ms);
    auto status = manager.status();
    assert(!status.running);
    std::cout << "  SIGKILL fallback ok\n";
}

void testExitCallback() {
    ProcessManager manager;
    std::mutex m;
    int exits = 0;
    std::string error;
    assert(manager.start(shell("exit 0"), {}, [&](const auto&) {
        std::lock_guard<std::mutex> lock(m);
        ++exits;
    }, &error));
    assert(waitFor([&] { std::lock_guard<std::mutex> lock(m); return exits == 1; }));
    std::cout << "  exit callback ok\n";
}

void testDescriptorsNotInherited() {
    // A descriptor opened without CLOEXEC (like an accepted IPC client) must
    // not leak into the child, or the peer never sees EOF.
    int pipeFds[2];
    assert(::pipe(pipeFds) == 0);
    // Move to high numbers so they can't collide with fds ls opens itself.
    int leaky[2] = {::fcntl(pipeFds[0], F_DUPFD, 200), ::fcntl(pipeFds[1], F_DUPFD, 200)};
    assert(leaky[0] >= 200 && leaky[1] >= 200);
    ::close(pipeFds[0]);
    ::close(pipeFds[1]);
    ProcessManager manager;
    std::mutex m;
    std::vector<std::string> fds;
    std::string error;
    assert(manager.start(shell("ls /proc/$$/fd"), [&](const std::string& line) {
        std::lock_guard<std::mutex> lock(m);
        fds.push_back(line);
    }, {}, &error));
    assert(waitFor([&] { return !manager.status().supervising; }));
    ::close(leaky[0]);
    ::close(leaky[1]);
    std::lock_guard<std::mutex> lock(m);
    for (const std::string& fd : fds) {
        assert(fd != std::to_string(leaky[0]) && fd != std::to_string(leaky[1]));
    }
    std::cout << "  no descriptor inheritance ok\n";
}

} // namespace

int main() {
    testFindExecutable();
    testOutputAndCleanExit();
    testMissingExecutable();
    testRestartBudget();
    testStopTerminatesLongRunningChild();
    testSigkillFallback();
    testExitCallback();
    testDescriptorsNotInherited();
    std::cout << "[PASS] test_process_manager\n";
    return 0;
}
