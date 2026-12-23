#pragma once

#include "media/CastMediaSession.hpp"
#include "platform/process/ProcessManager.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace titans::media {

struct MpvOptions {
    std::string executable = "mpv";
    std::string ipcSocketPath;  // where mpv's JSON IPC server listens
    bool fullscreen = true;
    bool hardwareDecode = true;
    std::string audioDevice = "default";  // "default": let mpv choose
    int displayIndex = 0;
};

// Drives mpv through its JSON IPC socket (--input-ipc-server). mpv is started
// on the first load and quit by stop(). Events are delivered from internal
// threads: the handler must not call back into this object synchronously.
class MpvPlayer final : public PlayerBackend {
public:
    using EventHandler = std::function<void(PlayerEvent, const std::string& detail)>;

    MpvPlayer(MpvOptions options, EventHandler onEvent);
    ~MpvPlayer() override;
    MpvPlayer(const MpvPlayer&) = delete;
    MpvPlayer& operator=(const MpvPlayer&) = delete;

    bool load(const std::string& url, double startTime, bool autoplay,
              const std::string& title, std::string* errorOut) override;
    void play() override;
    void pause() override;
    void seek(double seconds) override;
    void stop() override;
    void setVolume(double level) override;
    void setMuted(bool muted) override;
    [[nodiscard]] PlayerSnapshot snapshot() const override;

    // Builds mpv's command line (exposed for tests).
    [[nodiscard]] static std::vector<std::string> buildArguments(const MpvOptions& options);

private:
    bool ensureRunning(std::string* errorOut);
    bool command(const util::Json& args);
    void readLoop(int fd, std::uint64_t generation);
    void handleLine(const std::string& line, std::uint64_t generation);
    void shutdownConnection();
    void emit(std::uint64_t generation, PlayerEvent event, const std::string& detail = {});

    MpvOptions options_;
    EventHandler onEvent_;
    platform::ProcessManager process_;

    std::mutex writeMutex_;  // serializes writes to fd_ and connection changes
    int fd_ = -1;
    std::thread reader_;
    std::atomic_bool stopping_{false};
    std::atomic<std::uint64_t> generation_{0};  // bumps on every mpv launch

    mutable std::mutex stateMutex_;
    PlayerSnapshot state_;
};

} // namespace titans::media
