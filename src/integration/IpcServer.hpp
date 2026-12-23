#pragma once

#include "utilities/Json.hpp"

#include <atomic>
#include <functional>
#include <string>
#include <thread>

namespace titans::integration {

class IpcServer {
public:
    using StatusCallback = std::function<util::Json()>;
    using StartCallback = std::function<bool()>;
    using StopCallback = std::function<void()>;

    explicit IpcServer(std::string socketPath);
    ~IpcServer();

    bool start(StatusCallback status, StartCallback start, StopCallback stop,
               std::string* errorOut = nullptr);
    void stop() noexcept;
    bool isRunning() const noexcept;

private:
    void loop();
    util::Json handleRequest(const util::Json& request);
    std::string socketPath_;
    int fd_ = -1;
    std::atomic_bool running_{false};
    std::thread thread_;
    StatusCallback status_;
    StartCallback start_;
    StopCallback stop_;
};

} // namespace titans::integration
