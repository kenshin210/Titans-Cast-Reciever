#include "cast/OpenScreenReceiver.hpp"
#include "cast/authentication/DeveloperRootCertificate.hpp"
#include "core/ConfigManager.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

using titans::cast::DeveloperRootCertificateManager;
using titans::cast::OpenScreenReceiver;
using titans::cast::OpenScreenReceiverOptions;
using titans::cast::OpenScreenState;
using namespace std::chrono_literals;

namespace fs = std::filesystem;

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

std::string readFile(const fs::path& path) {
    std::ifstream in(path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

unsigned int fileMode(const fs::path& path) {
    struct stat st {};
    assert(::stat(path.c_str(), &st) == 0);
    return st.st_mode & 0777;
}

fs::path makeTempDir(const std::string& name) {
    fs::path dir = fs::temp_directory_path() /
                   (name + "-" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

// Writes a stand-in for Open Screen's cast_receiver: it records its argv,
// prints the same marker lines the real binary prints, then behaves
// according to `mode`.
fs::path writeFakeReceiver(const fs::path& dir, const std::string& body) {
    fs::path script = dir / "fake_cast_receiver.sh";
    std::ofstream out(script);
    out << "#!/bin/sh\n"
        << "printf '%s\\n' \"$@\" > \"" << (dir / "argv.txt").string() << "\"\n"
        << body;
    out.close();
    fs::permissions(script, fs::perms::owner_all);
    return script;
}

void testDeveloperRootCertificate() {
    const fs::path dir = makeTempDir("titans-devroot");
    DeveloperRootCertificateManager certs(dir.string());
    std::string error;
    auto first = certs.ensure(&error);
    assert(first && error.empty());
    assert(first->regenerated);
    assert(fs::exists(first->certificatePath) && fs::exists(first->privateKeyPath));
    assert(fileMode(first->privateKeyPath) == 0600);
    assert(fileMode(dir) == 0700);
    const std::string pem = readFile(first->certificatePath);
    assert(pem.find("BEGIN CERTIFICATE") != std::string::npos);
    // Valid for roughly a year, not Open Screen's 3 days.
    const auto remaining = first->notAfter - std::chrono::system_clock::now();
    assert(remaining > std::chrono::hours(24 * 360));

    // Second call reuses the same files.
    auto second = certs.ensure(&error);
    assert(second && !second->regenerated);
    assert(readFile(second->certificatePath) == pem);

    // A renewal window longer than the validity forces regeneration.
    DeveloperRootCertificateManager renewing(dir.string(), std::chrono::hours(24 * 365),
                                             std::chrono::hours(24 * 400));
    auto third = renewing.ensure(&error);
    assert(third && third->regenerated);
    assert(readFile(third->certificatePath) != pem);

    // A corrupted key is detected and replaced.
    std::ofstream(third->privateKeyPath) << "garbage";
    auto fourth = certs.ensure(&error);
    assert(fourth && fourth->regenerated);
    fs::remove_all(dir);
    std::cout << "  developer root certificate ok\n";
}

void testLocateExecutable() {
    const fs::path dir = makeTempDir("titans-locate");
    fs::path fake = writeFakeReceiver(dir, "exit 0\n");
    std::vector<std::string> searched;
    // Explicit path wins and is not silently replaced.
    assert(OpenScreenReceiver::locateExecutable(fake.string(), &searched) ==
           fs::canonical(fake).string());
    searched.clear();
    assert(OpenScreenReceiver::locateExecutable((dir / "missing").string(), &searched).empty());
    assert(searched.size() == 1);
    // Environment override.
    ::setenv("TITANS_OPENSCREEN_RECEIVER", fake.c_str(), 1);
    assert(OpenScreenReceiver::locateExecutable("") == fs::canonical(fake).string());
    ::unsetenv("TITANS_OPENSCREEN_RECEIVER");
    fs::remove_all(dir);
    std::cout << "  locateExecutable ok\n";
}

void testLifecycleWithFakeReceiver() {
    const fs::path dir = makeTempDir("titans-osr");
    fs::path fake = writeFakeReceiver(dir,
        "echo '[INFO:cast_service.cc(1):T0] CastService is running. CTRL-C (SIGINT), or send a SIGTERM to exit.'\n"
        "sleep 0.3\n"
        "echo '[INFO:streaming_playback_controller.cc(123):T0] Successfully negotiated a session, creating players.'\n"
        "sleep 0.3\n"
        "echo '[INFO:streaming_playback_controller.cc(101):T0] Receivers are currently destroying, resetting SDL players.'\n"
        "exec sleep 30\n");

    OpenScreenReceiverOptions options;
    options.executable = fake.string();
    options.interfaceName = "eth-test0";
    options.friendlyName = "Living Room";
    options.port = 8123;
    options.certificateDirectory = (dir / "certs").string();

    OpenScreenReceiver receiver;
    std::string error;
    assert(receiver.start(options, &error));
    assert(waitFor([&] { return receiver.state() == OpenScreenState::Streaming; }));
    assert(waitFor([&] { return receiver.state() == OpenScreenState::Ready; }));

    const std::string argv = readFile(dir / "argv.txt");
    const std::string cert = receiver.developerCertificatePath();
    assert(argv.find("--developer-certificate=" + cert) != std::string::npos);
    assert(argv.find("--private-key=") != std::string::npos);
    assert(argv.find("--friendly-name=Living Room") != std::string::npos);
    assert(argv.find("--port=8123") != std::string::npos);
    assert(argv.substr(argv.size() - 10) == "eth-test0\n"); // interface is last

    titans::util::Json status = receiver.status();
    assert(status.at("state").asString() == "ready");
    assert(status.at("sessionsStarted").asInt() == 1);
    assert(status.at("launches").asInt() == 1);
    assert(status.at("chromeLaunchCommand").asString().find(
        "--cast-developer-certificate-path=" + cert) != std::string::npos);
    assert(status.at("recentLog").asArray().size() == 3);

    receiver.stop();
    assert(receiver.state() == OpenScreenState::Stopped);
    assert(!receiver.isRunning());
    fs::remove_all(dir);
    std::cout << "  lifecycle + state tracking ok\n";
}

void testCrashingReceiverIsReportedFailed() {
    const fs::path dir = makeTempDir("titans-osr-crash");
    fs::path fake = writeFakeReceiver(dir,
        "echo '[FATAL:main.cc(106):T0] Invalid interface eth-test0 specified.'\nexit 1\n");
    OpenScreenReceiverOptions options;
    options.executable = fake.string();
    options.interfaceName = "eth-test0";
    options.certificateDirectory = (dir / "certs").string();

    OpenScreenReceiver receiver;
    std::string error;
    assert(receiver.start(options, &error));
    // Supervisor restarts with backoff (1s, 2s, ...) and eventually gives up;
    // we only check that the failure is surfaced, not wait for the budget.
    assert(waitFor([&] {
        auto s = receiver.status();
        return s.contains("lastError") &&
               s.at("lastError").asString().find("Invalid interface") != std::string::npos;
    }));
    receiver.stop();
    fs::remove_all(dir);
    std::cout << "  crash surfaced ok\n";
}

void testIdleRotation() {
    const fs::path dir = makeTempDir("titans-osr-rotate");
    fs::path fake = writeFakeReceiver(dir,
        "echo '[INFO:cast_service.cc(1):T0] CastService is running.'\nexec sleep 30\n");
    OpenScreenReceiverOptions options;
    options.executable = fake.string();
    options.interfaceName = "eth-test0";
    options.certificateDirectory = (dir / "certs").string();
    options.rotateAfter = std::chrono::minutes(0);      // always "old"
    options.rotationCheckInterval = std::chrono::seconds(1);

    OpenScreenReceiver receiver;
    std::string error;
    assert(receiver.start(options, &error));
    assert(waitFor([&] { return receiver.status().at("rotations").asInt() >= 1; }, 5s));
    assert(waitFor([&] { return receiver.state() == OpenScreenState::Ready; }));
    receiver.stop();
    fs::remove_all(dir);
    std::cout << "  idle certificate rotation ok\n";
}

void testStartFailures() {
    OpenScreenReceiver receiver;
    OpenScreenReceiverOptions options;
    std::string error;
    assert(!receiver.start(options, &error));      // no executable
    assert(!error.empty());
    assert(receiver.state() == OpenScreenState::Failed);
    std::cout << "  start validation ok\n";
}

void testConfigBackendField() {
    titans::core::ConfigManager manager;
    titans::util::Json raw = titans::util::Json::object();
    raw["schema_version"] = 1;
    auto loaded = manager.loadFromJson(raw);
    assert(loaded.ok);
    assert(loaded.config.backend == "openscreen");     // default
    raw["backend"] = "native";
    loaded = manager.loadFromJson(raw);
    assert(loaded.ok && loaded.config.backend == "native");
    raw["backend"] = "bogus";
    loaded = manager.loadFromJson(raw);
    assert(!loaded.ok);
    std::cout << "  config backend field ok\n";
}

} // namespace

int main() {
    testDeveloperRootCertificate();
    testLocateExecutable();
    testLifecycleWithFakeReceiver();
    testCrashingReceiverIsReportedFailed();
    testIdleRotation();
    testStartFailures();
    testConfigBackendField();
    std::cout << "[PASS] test_openscreen_backend\n";
    return 0;
}
