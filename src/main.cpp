#include "core/ConfigManager.hpp"
#include "core/ReceiverController.hpp"
#include "integration/IpcServer.hpp"
#include "platform/logging/Logger.hpp"

#include <csignal>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <thread>

using titans::core::ConfigManager;
using titans::core::ReceiverController;

namespace {

std::atomic_bool stopRequested{false};

void onSignal(int) {
    stopRequested.store(true);
}

} // namespace

std::filesystem::path userConfigPath() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    std::filesystem::path base = (xdg && *xdg) ? std::filesystem::path(xdg)
                               : (home && *home) ? std::filesystem::path(home) / ".config"
                                                 : std::filesystem::path("/tmp");
    return base / "titans-cast-receiver" / "config.json";
}

int main(int argc, char** argv) {
    std::string configPath;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 ||
            std::strcmp(argv[i], "-h") == 0) {
            std::cout
                << "Usage: titans-cast-receiver [--config path]\n"
                << "  Without --config, uses " << userConfigPath().string()
                << "\n  (created with defaults on first run).\n"
                << "  Control a running receiver with titans-cast-ctl.\n";
            return 0;
        }
        if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            configPath = argv[++i];
        } else {
            std::cerr << "[Titans] Unknown argument: " << argv[i] << " (see --help)\n";
            return 2;
        }
    }

    ConfigManager configManager;
    if (configPath.empty()) {
        configPath = userConfigPath().string();
        std::error_code ec;
        if (!std::filesystem::exists(configPath, ec)) {
            titans::core::ReceiverConfig defaults = ConfigManager::defaults();
            defaults.enabled = true;
            std::string error;
            if (configManager.update(defaults).valid &&
                configManager.saveToFile(configPath, &error)) {
                std::cout << "[Titans] Wrote default configuration to " << configPath << '\n';
            } else {
                std::cerr << "[Titans] Could not write default configuration to "
                          << configPath << ": " << error << '\n';
                return 1;
            }
        }
    }
    titans::core::ConfigLoadResult loaded =
        configManager.loadFromFile(configPath);
    if (!loaded.ok) {
        for (const std::string& error : loaded.errors) {
            std::cerr << "[Titans] " << error << '\n';
        }
        return 1;
    }
    for (const std::string& warning : loaded.warnings) {
        std::cerr << "[Titans] warning: " << warning << '\n';
    }
    titans::core::ReceiverConfig config = loaded.config;
    auto& logger = titans::platform::Logger::instance();
    if (auto level = titans::platform::parseLogLevel(config.loggingLevel)) logger.setLevel(*level);
    logger.setJsonOutput(config.logJson);

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    ReceiverController receiver(config);
    std::string error;
    if (config.enabled && !receiver.start(&error)) {
        std::cerr << "[Titans] Receiver start failed: " << error << '\n';
        return 1;
    }

    titans::integration::IpcServer ipc(
        config.ipcSocketPath.empty()
            ? ConfigManager::defaultIpcSocketPath()
            : config.ipcSocketPath);
    if (!ipc.start(
            [&]() { return receiver.status(); },
            [&]() { std::string startError; return receiver.start(&startError); },
            [&]() { receiver.stop(); },
            &error)) {
        std::cerr << "[Titans] IPC start failed: " << error << '\n';
        return 1;
    }

    std::cout << "[Titans] Cast receiver listening on port "
              << config.castPort << '\n';
    while (!stopRequested.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    ipc.stop();
    receiver.stop();
    return 0;
}
