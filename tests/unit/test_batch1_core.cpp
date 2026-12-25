#include "core/ConfigManager.hpp"
#include "core/EventBus.hpp"
#include "core/Metrics.hpp"
#include "core/StateMachine.hpp"
#include "platform/logging/Logger.hpp"
#include "utilities/Json.hpp"

#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <unistd.h>

namespace {

using namespace titans::core;
using namespace titans::platform;
using namespace titans::util;

void testJsonParserAndSerializer() {
    const std::string raw = R"({
        "name": "Titans \"Cast\"\nRoom",
        "port": 8009,
        "ratio": 1.777,
        "enabled": true,
        "nothing": null,
        "codecs": ["H264", "OPUS"],
        "unicode": "Aé"
    })";

    const Json parsed = Json::parse(raw);
    assert(parsed.isObject());
    assert(parsed.at("name").asString() == "Titans \"Cast\"\nRoom");
    assert(parsed.at("port").asInt() == 8009);
    assert(parsed.at("ratio").asDouble() > 1.77 && parsed.at("ratio").asDouble() < 1.78);
    assert(parsed.at("enabled").asBool() == true);
    assert(parsed.at("nothing").isNull());
    assert(parsed.at("codecs").asArray().size() == 2);
    assert(parsed.at("codecs").asArray()[0].asString() == "H264");
    assert(parsed.at("unicode").asString() == "Aé");

    // Round-trip dump and re-parse
    const std::string serialized = parsed.dump(2);
    const Json reparsed = Json::parse(serialized);
    assert(reparsed == parsed);

    // Reject malformed inputs
    std::string err;
    assert(!Json::tryParse("{bad}", &err).has_value());
    assert(!err.empty());
    assert(!Json::tryParse("{\"a\": 01}", &err).has_value());
    assert(!Json::tryParse("[1, 2,]", &err).has_value());
    assert(!Json::tryParse("{\"a\": 1} trailing", &err).has_value());
    std::cout << "[PASS] testJsonParserAndSerializer\n";
}

void testLoggerFilteringAndRedaction() {
    Logger& logger = Logger::instance();
    logger.resetDefaults();
    logger.setConsoleOutput(false);
    logger.setLevel(LogLevel::Info);

    std::vector<LogRecord> records;
    std::vector<std::string> formattedLines;
    logger.setSink([&](const LogRecord& rec, const std::string& line) {
        records.push_back(rec);
        formattedLines.push_back(line);
    });

    logger.debug("test", "should be filtered out");
    assert(records.empty());

    logger.info("auth",
                "Received aes_key=ABCDEF1234567890 and -----BEGIN PRIVATE KEY-----abc-----END PRIVATE KEY-----",
                {{"client", "phone-1"}, {"aes_iv_mask", "1122334455667788"}});

    assert(records.size() == 1);
    assert(records[0].level == LogLevel::Info);
    assert(records[0].message.find("ABCDEF1234567890") == std::string::npos);
    assert(records[0].message.find("[REDACTED_PRIVATE_KEY]") != std::string::npos);
    assert(records[0].context.at("client") == "phone-1");
    assert(records[0].context.at("aes_iv_mask") == "[REDACTED]");

    logger.setJsonOutput(true);
    logger.warn("net", "interface flapping", {{"iface", "wlan0"}});
    assert(formattedLines.size() == 2);
    const Json jsonLog = Json::parse(formattedLines[1]);
    assert(jsonLog.at("level").asString() == "warn");
    assert(jsonLog.at("module").asString() == "net");
    assert(jsonLog.at("context").at("iface").asString() == "wlan0");

    logger.resetDefaults();
    std::cout << "[PASS] testLoggerFilteringAndRedaction\n";
}

void testEventBusPubSubAndScopedUnsubscribe() {
    EventBus bus;
    int permanentCount = 0;
    int scopedCount = 0;

    const auto subId = bus.subscribe([&](const EventEnvelope& env) {
        ++permanentCount;
        assert(env.sequenceNumber >= 1);
    });

    {
        ScopedSubscription scoped = bus.subscribeScoped([&](const EventEnvelope& env) {
            ++scopedCount;
            assert(eventTypeName(env.payload) == "ReceiverStarted");
        });
        assert(bus.subscriberCount() == 2);
        bus.publish(ReceiverStartedEvent{"Titans Cast", "wlan0", 8009});
        assert(permanentCount == 1);
        assert(scopedCount == 1);
    }

    assert(bus.subscriberCount() == 1);
    bus.publish(ClientConnectedEvent{"c1", "192.168.1.50"});
    assert(permanentCount == 2);
    assert(scopedCount == 1);

    bus.unsubscribe(subId);
    assert(bus.subscriberCount() == 0);
    assert(bus.publishedCount() == 2);
    std::cout << "[PASS] testEventBusPubSubAndScopedUnsubscribe\n";
}

void testStateMachineTransitionsGuardsAndTimeouts() {
    StateTimeouts timeouts;
    timeouts.connecting = std::chrono::milliseconds(50);
    timeouts.starting = std::chrono::milliseconds(50);
    StateMachine sm(timeouts);

    int cleanupCalls = 0;
    std::vector<std::pair<ReceiverState, ReceiverState>> observed;
    sm.setCleanupCallback([&](ReceiverState, ReceiverState) { ++cleanupCalls; });
    sm.setTransitionCallback([&](ReceiverState from, ReceiverState to, const std::string&) {
        observed.emplace_back(from, to);
    });

    assert(sm.state() == ReceiverState::Stopped);
    assert(!sm.canStartStream());

    // Invalid jump directly from STOPPED to STREAMING or DISCOVERABLE
    assert(!sm.transitionTo(ReceiverState::Streaming).ok);
    assert(!sm.transitionTo(ReceiverState::Discoverable).ok);

    // Valid startup lifecycle
    assert(sm.transitionTo(ReceiverState::Starting, "user start").ok);
    assert(sm.transitionTo(ReceiverState::Discoverable, "mdns active").ok);
    assert(sm.transitionTo(ReceiverState::Connecting, "tls accepted").ok);
    assert(sm.transitionTo(ReceiverState::Authenticating, "challenge sent").ok);
    assert(sm.transitionTo(ReceiverState::SessionReady, "auth ok").ok);

    // Stream guard: cannot enter STREAMING without an active session ID
    assert(!sm.canStartStream());
    const auto blockedStream = sm.transitionTo(ReceiverState::Streaming, "missing session");
    assert(!blockedStream.ok);
    assert(sm.state() == ReceiverState::SessionReady);

    // Provide session ID and enter STREAMING
    sm.setActiveSessionId("sess-001");
    assert(sm.canStartStream());
    assert(sm.transitionTo(ReceiverState::Streaming, "mirroring started").ok);
    assert(sm.state() == ReceiverState::Streaming);

    // Disconnect returns to DISCOVERABLE and triggers cleanup + clears session
    assert(sm.transitionTo(ReceiverState::Discoverable, "sender stopped").ok);
    assert(cleanupCalls == 1);
    assert(!sm.activeSessionId().has_value());

    // Timeout test in CONNECTING returns to DISCOVERABLE
    assert(sm.transitionTo(ReceiverState::Connecting, "incoming tcp").ok);
    const auto futureNow = StateMachine::Clock::now() + std::chrono::milliseconds(200);
    const auto timeoutRes = sm.checkTimeout(futureNow);
    assert(timeoutRes.ok);
    assert(sm.state() == ReceiverState::Discoverable);

    // Error -> Recovering -> Discoverable -> Stopping -> Stopped
    assert(sm.transitionTo(ReceiverState::Error, "socket crash").ok);
    assert(sm.lastError() == "socket crash");
    assert(sm.transitionTo(ReceiverState::Recovering, "auto recover").ok);
    assert(sm.transitionTo(ReceiverState::Discoverable, "recovered").ok);
    assert(sm.lastError().empty());
    assert(sm.transitionTo(ReceiverState::Stopping, "shutdown").ok);
    assert(sm.transitionTo(ReceiverState::Stopped, "clean exit").ok);
    assert(observed.size() == sm.history().size());

    std::cout << "[PASS] testStateMachineTransitionsGuardsAndTimeouts\n";
}

void testConfigManagerValidationMigrationAndAtomicSave() {
    ConfigManager cm;
    const ReceiverConfig def = cm.get();
    assert(ConfigManager::validate(def).valid);
    assert(def.receiverName == "Titans Cast");
    assert(def.castPort == 8009);
    assert(def.parsedResolution().width == 1920);
    assert(def.parsedResolution().height == 1080);

    // Test legacy v0 migration (no schema_version, legacy keys)
    const Json legacy = Json::parse(R"({
        "friendly_name": "Arch HTPC",
        "log_level": "debug",
        "max_resolution": "2560x1440",
        "max_frame_rate": 60
    })");
    const ConfigLoadResult migrated = cm.loadFromJson(legacy);
    assert(migrated.ok);
    assert(migrated.migrated);
    assert(migrated.config.schemaVersion == ReceiverConfig::kCurrentSchemaVersion);
    assert(migrated.config.receiverName == "Arch HTPC");
    assert(migrated.config.loggingLevel == "debug");
    assert(migrated.config.parsedResolution().width == 2560);

    // Reject invalid settings (loopback interface, bad port, bad resolution)
    ReceiverConfig bad = cm.get();
    bad.networkInterface = "lo";
    bad.castPort = 80;
    bad.maxResolution = "not-a-res";
    const ConfigValidationResult badRes = ConfigManager::validate(bad);
    assert(!badRes.valid);
    assert(badRes.errors.size() >= 3);

    // Runtime IPC JSON patch (valid & invalid)
    const auto goodPatch = cm.applyJsonPatch(Json::parse(R"({"receiver_name": "Bedroom TV", "fullscreen": false})"));
    assert(goodPatch.valid);
    assert(cm.get().receiverName == "Bedroom TV");
    assert(cm.get().fullscreen == false);

    const auto badPatch = cm.applyJsonPatch(Json::parse(R"({"max_frame_rate": 500})"));
    assert(!badPatch.valid);
    assert(cm.get().receiverName == "Bedroom TV"); // Unchanged after failed patch

    // Atomic save + reload from disk
    const std::filesystem::path tmpCfg = std::filesystem::temp_directory_path() / "titans_batch1_test_cfg.json";
    std::string saveErr;
    assert(cm.saveToFile(tmpCfg, &saveErr));

    ConfigManager cmReloaded;
    const ConfigLoadResult loaded = cmReloaded.loadFromFile(tmpCfg);
    assert(loaded.ok);
    assert(!loaded.migrated);
    assert(loaded.config == cm.get());

    std::filesystem::remove(tmpCfg);
    std::cout << "[PASS] testConfigManagerValidationMigrationAndAtomicSave\n";
}

void testInvalidRuntimeDirFallsBackForIpc() {
    const char* previous = std::getenv("XDG_RUNTIME_DIR");
    const std::string previousValue = previous ? previous : "";
    const bool hadPrevious = previous != nullptr;
    assert(::setenv("XDG_RUNTIME_DIR", "/proc/self/fd/999999", 1) == 0);
    const std::string expected =
        "/tmp/titans-cast-receiver-" + std::to_string(::getuid()) + ".sock";
    assert(ConfigManager::defaultIpcSocketPath() == expected);
    if (hadPrevious) {
        assert(::setenv("XDG_RUNTIME_DIR", previousValue.c_str(), 1) == 0);
    } else {
        assert(::unsetenv("XDG_RUNTIME_DIR") == 0);
    }
}

// A config made on one PC, or by another user, must also work on the next one.
void testConfigWorksOnAnotherComputer() {
    const Json saved = ConfigManager::defaults().toJson();
    assert(saved.at("ipc_socket_path").asString().empty());
    assert(saved.at("cert_dir").asString().empty());

    const std::filesystem::path file = std::filesystem::temp_directory_path() / "titans_batch1_moved_cfg.json";
    const auto load = [&](const std::string& socket, const std::string& certs) {
        std::ofstream(file) << R"({"schema_version": 1, "ipc_socket_path": ")" << socket
                            << R"(", "cert_dir": ")" << certs << "\"}";
        ConfigManager cm;
        const ConfigLoadResult loaded = cm.loadFromFile(file);
        assert(loaded.ok);
        return loaded.config;
    };
    for (const char* old : {"/run/user/4242/titans-cast-receiver.sock", "/tmp/titans-cast-receiver-4242.sock", ""}) {
        const auto moved = load(old, "/home/nobody-here/.config/titans-cast-receiver/certs");
        assert(moved.ipcSocketPath == ConfigManager::defaultIpcSocketPath());
        assert(moved.certDir == ConfigManager::defaultCertDir());
    }
    const auto chosen = load("/run/user/4242/mine.sock", "/srv/certs");
    assert(chosen.ipcSocketPath == "/run/user/4242/mine.sock");
    assert(chosen.certDir == "/srv/certs");
    std::filesystem::remove(file);
    std::cout << "[PASS] testConfigWorksOnAnotherComputer\n";
}

void testMetricsSnapshot() {
    Metrics metrics;
    metrics.recordSessionStarted();
    metrics.recordVideoFrameDecoded(4.0);
    metrics.recordVideoFrameDecoded(6.0);
    metrics.recordVideoFrameDropped();
    metrics.recordAudioFrameDecoded();
    metrics.recordPacketReceived(1200);
    metrics.recordPacketsLost(2);
    metrics.setJitterMs(1.5);
    metrics.setAvSyncOffsetMs(-3.2);

    const MetricsSnapshot snap = metrics.snapshot();
    assert(snap.sessionsStarted == 1);
    assert(snap.videoFramesDecoded == 2);
    assert(snap.avgVideoDecodeMs > 4.99 && snap.avgVideoDecodeMs < 5.01);
    assert(snap.videoFramesDropped == 1);
    assert(snap.bytesReceived == 1200);
    assert(snap.packetsLost == 2);

    const Json j = snap.toJson();
    assert(j.at("video_frames_decoded").asInt() == 2);
    metrics.reset();
    assert(metrics.snapshot().videoFramesDecoded == 0);
    std::cout << "[PASS] testMetricsSnapshot\n";
}

} // namespace

int main() {
    testJsonParserAndSerializer();
    testLoggerFilteringAndRedaction();
    testEventBusPubSubAndScopedUnsubscribe();
    testStateMachineTransitionsGuardsAndTimeouts();
    testConfigManagerValidationMigrationAndAtomicSave();
    testInvalidRuntimeDirFallsBackForIpc();
    testConfigWorksOnAnotherComputer();
    testMetricsSnapshot();
    std::cout << "ALL BATCH 1 CORE UNIT TESTS PASSED.\n";
    return 0;
}
