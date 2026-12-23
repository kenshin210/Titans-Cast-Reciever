#pragma once

#include "cast/wire/CastMessage.hpp"
#include "platform/network/SocketProvider.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace titans::cast {

class CastServer {
public:
    using MessageCallback = std::function<void(std::uint64_t connectionId,
                                               const CastMessage& message)>;

    CastServer(std::string bindAddress, std::uint16_t port,
               std::string certificatePath, std::string privateKeyPath);
    ~CastServer();

    bool start(MessageCallback callback, std::string* errorOut = nullptr);
    void stop() noexcept;
    bool isRunning() const noexcept;
    bool send(std::uint64_t connectionId, const CastMessage& message);
    std::size_t connectionCount() const;

private:
    void acceptLoop();
    void clientLoop(std::uint64_t connectionId, platform::Socket socket);

    std::string bindAddress_;
    std::uint16_t port_;
    std::string certificatePath_;
    std::string privateKeyPath_;
    std::atomic_bool running_{false};
    std::thread acceptThread_;
    MessageCallback callback_;
    mutable std::mutex mutex_;
    std::unordered_map<std::uint64_t, platform::Socket> clients_;
    std::unordered_map<std::uint64_t, void*> sslClients_;
    std::uint64_t nextConnectionId_ = 1;
};

} // namespace titans::cast
