#include "cast/CastServer.hpp"

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <cstring>
#include <chrono>
#include <thread>
#include <vector>

namespace titans::cast {

CastServer::CastServer(std::string bindAddress, std::uint16_t port,
                       std::string certificatePath, std::string privateKeyPath)
    : bindAddress_(std::move(bindAddress)),
      port_(port),
      certificatePath_(std::move(certificatePath)),
      privateKeyPath_(std::move(privateKeyPath)) {}

CastServer::~CastServer() { stop(); }

bool CastServer::start(MessageCallback callback, std::string* errorOut) {
    if (running_) return true;
    callback_ = std::move(callback);
    running_ = true;
    acceptThread_ = std::thread(&CastServer::acceptLoop, this);
    (void)errorOut;
    return true;
}

void CastServer::stop() noexcept {
    if (!running_) return;
    running_.store(false);
    if (acceptThread_.joinable()) acceptThread_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    sslClients_.clear();
    clients_.clear();
}

bool CastServer::isRunning() const noexcept { return running_; }

std::size_t CastServer::connectionCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sslClients_.size();
}

bool CastServer::send(std::uint64_t connectionId, const CastMessage& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sslClients_.find(connectionId);
    if (it == sslClients_.end() || !it->second) return false;
    std::vector<std::uint8_t> frame = message.encode();
    int written = SSL_write(static_cast<SSL*>(it->second),
                            frame.data(), static_cast<int>(frame.size()));
    return written == static_cast<int>(frame.size());
}

void CastServer::acceptLoop() {
    SSL_library_init();
    SSL_load_error_strings();
    OpenSSL_add_all_algorithms();
    const SSL_METHOD* method = TLS_server_method();
    SSL_CTX* context = SSL_CTX_new(method);
    if (!context) { running_ = false; return; }
    if (SSL_CTX_use_certificate_chain_file(context, certificatePath_.c_str()) <= 0 ||
        SSL_CTX_use_PrivateKey_file(context, privateKeyPath_.c_str(), SSL_FILETYPE_PEM) <= 0 ||
        SSL_CTX_check_private_key(context) <= 0) {
        SSL_CTX_free(context);
        running_ = false;
        return;
    }

    platform::SocketError error;
    auto listener = platform::SocketProvider::createTcpListener(
        bindAddress_, port_, 16, true, &error);
    if (!listener) { SSL_CTX_free(context); running_ = false; return; }

    while (running_) {
        bool wouldBlock = false;
        auto accepted = listener->accept(nullptr, &wouldBlock, &error);
        if (!accepted) {
            if (wouldBlock) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            continue;
        }
        accepted->setNoDelay(true);
        accepted->setNonBlocking(false);
        const std::uint64_t connectionId = nextConnectionId_++;
        std::thread(&CastServer::clientLoop, this, connectionId, std::move(*accepted)).detach();
        (void)context;
    }
    SSL_CTX_free(context);
}

void CastServer::clientLoop(std::uint64_t connectionId, platform::Socket socket) {
    SSL_library_init();
    SSL_CTX* context = nullptr;
    SSL* ssl = nullptr;
    // Recreate context for this accepted connection. This is safe because the
    // listener is also responsible for stopping and the context is short-lived.
    const SSL_METHOD* method = TLS_server_method();
    context = SSL_CTX_new(method);
    if (!context || SSL_CTX_use_certificate_chain_file(context, certificatePath_.c_str()) <= 0 ||
        SSL_CTX_use_PrivateKey_file(context, privateKeyPath_.c_str(), SSL_FILETYPE_PEM) <= 0) {
        if (context) SSL_CTX_free(context);
        return;
    }
    ssl = SSL_new(context);
    if (!ssl) { SSL_CTX_free(context); return; }
    SSL_set_fd(ssl, socket.nativeHandle());
    if (SSL_accept(ssl) <= 0) {
        SSL_free(ssl);
        SSL_CTX_free(context);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sslClients_[connectionId] = ssl;
        clients_[connectionId] = std::move(socket);
    }

    CastFrameCodec codec;
    std::uint8_t buffer[4096];
    while (running_) {
        int received = SSL_read(ssl, buffer, sizeof(buffer));
        if (received <= 0) break;
        codec.append(buffer, static_cast<std::size_t>(received));
        for (const CastMessage& message : codec.drainMessages()) {
            if (callback_) callback_(connectionId, message);
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        sslClients_.erase(connectionId);
        clients_.erase(connectionId);
    }
    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(context);
}

} // namespace titans::cast
