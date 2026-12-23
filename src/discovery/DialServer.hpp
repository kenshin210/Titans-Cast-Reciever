#pragma once

// DIAL 2.1 server: the "smart TV" discovery-and-launch protocol that apps such
// as YouTube use for TVs without Chromecast built in.
//
//  * SSDP (UDP 239.255.255.250:1900) answers M-SEARCH for the DIAL service
//    with a LOCATION pointing at our device description.
//  * HTTP: GET /dd.xml (device description + Application-URL header),
//    GET/POST /apps/<name>, DELETE /apps/<name>/run, POST /apps/<name>/dial_data.
//
// Applications plug in through DialApplication; the server only speaks DIAL.

#include "utilities/Json.hpp"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace titans::discovery {

class DialApplication {
public:
    enum class LaunchResult { Started, AlreadyRunning, Failed };

    virtual ~DialApplication() = default;
    // The DIAL application name, as used in /apps/<name> (case-sensitive).
    [[nodiscard]] virtual std::string name() const = 0;
    // payload: the POST body (URL-encoded text, already size-checked).
    // additionalDataUrl: where the launched app may POST its dial_data.
    virtual LaunchResult launch(const std::string& payload, const std::string& additionalDataUrl,
                                std::string* errorOut) = 0;
    virtual void stop() = 0;
    [[nodiscard]] virtual bool isRunning() const = 0;
    // Whether a request carrying this Origin header may control the app.
    // Requests without an Origin header (native apps) are always allowed.
    [[nodiscard]] virtual bool allowsOrigin(const std::string& origin) const;
    // Whether a launch body is acceptable (charset/shape); size is checked by the server.
    [[nodiscard]] virtual bool acceptsPayload(const std::string& payload) const;
};

struct DialServerOptions {
    std::string friendlyName = "Titans Cast";
    std::string uuid;               // UDN without "uuid:"; derived from deviceId if empty
    std::string interfaceIpv4;      // address advertised in LOCATION and Application-URL
    std::string interfaceNetmask;   // SSDP replies only go to this subnet (and loopback)
    std::uint16_t httpPort = 56789; // 0: pick a free port (tests)
    std::uint16_t ssdpPort = 1900;  // tests use another port
    bool joinMulticast = true;      // tests disable this
};

struct HttpRequest {
    std::string method;
    std::string target;
    std::map<std::string, std::string> headers; // keys lower-cased
    std::string body;
};

class DialServer {
public:
    static constexpr std::size_t kMaxPayload = 4096;
    static constexpr const char* kServiceType = "urn:dial-multiscreen-org:service:dial:1";
    static constexpr const char* kDeviceType = "urn:dial-multiscreen-org:device:dial:1";

    DialServer() = default;
    ~DialServer();
    DialServer(const DialServer&) = delete;
    DialServer& operator=(const DialServer&) = delete;

    void addApplication(std::shared_ptr<DialApplication> app);
    bool start(const DialServerOptions& options, std::string* errorOut = nullptr);
    void stop() noexcept;
    [[nodiscard]] bool isRunning() const noexcept { return running_.load(); }
    [[nodiscard]] std::uint16_t httpPort() const noexcept { return boundHttpPort_.load(); }
    [[nodiscard]] util::Json status() const;

    // ---- pure helpers (unit-tested) ----
    // Parses one request; returns nullopt on malformed input. Body is taken
    // from `raw` after the header block (caller ensures it is complete).
    static std::optional<HttpRequest> parseRequest(const std::string& raw);
    // Returns the ST to answer with, or nullopt if the datagram is not an
    // M-SEARCH we should answer.
    static std::optional<std::string> matchSearch(const std::string& datagram);
    static std::string uuidFromDeviceId(const std::string& deviceId);
    static std::string xmlEscape(const std::string& text);
    static bool inSubnet(const std::string& address, const std::string& networkIpv4,
                         const std::string& netmask);

    // Builds the full HTTP response for a request (no I/O); peerIsLoopback
    // gates dial_data.
    std::string handle(const HttpRequest& request, bool peerIsLoopback);

private:
    void run();
    void answerSearch(int udpFd);
    void serveConnection(int clientFd, bool peerIsLoopback);
    void sendNotify(int udpFd, bool alive);
    std::string ssdpResponse(const std::string& st) const;
    std::string deviceDescription() const;
    std::string baseUrl() const;
    std::shared_ptr<DialApplication> findApp(const std::string& name) const;

    DialServerOptions options_;
    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<DialApplication>> apps_;
    std::map<std::string, std::string> dialData_; // app name -> additionalData XML-safe text
    std::atomic_bool running_{false};
    std::atomic_bool stopRequested_{false};
    std::atomic<std::uint16_t> boundHttpPort_{0};
    std::atomic<std::uint64_t> searches_{0};
    std::atomic<std::uint64_t> launches_{0};
    int udpFd_ = -1;
    int tcpFd_ = -1;
    int wakePipe_[2] = {-1, -1};
    std::thread thread_;
};

} // namespace titans::discovery
