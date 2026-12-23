#include "discovery/DialServer.hpp"

#include "platform/logging/Logger.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <sstream>

namespace titans::discovery {

namespace {

constexpr const char* kSsdpGroup = "239.255.255.250";
constexpr std::size_t kMaxHeaderBytes = 8192;
constexpr int kNotifyIntervalMs = 15 * 60 * 1000;
constexpr int kConnectionTimeoutMs = 2000;
constexpr int kMaxRepliesPerSecond = 50;

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string trim(const std::string& text) {
    std::size_t start = 0;
    std::size_t end = text.size();
    while (start < end && (text[start] == ' ' || text[start] == '\t')) ++start;
    while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r')) {
        --end;
    }
    return text.substr(start, end - start);
}

bool startsWith(const std::string& text, const std::string& prefix) {
    return text.compare(0, prefix.size(), prefix) == 0;
}

const char* reasonPhrase(int code) {
    switch (code) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 503: return "Service Unavailable";
    default: return "Error";
    }
}

std::string response(int code, const std::vector<std::pair<std::string, std::string>>& headers,
                     const std::string& body = {}, const std::string& contentType = {}) {
    std::ostringstream out;
    out << "HTTP/1.1 " << code << ' ' << reasonPhrase(code) << "\r\n";
    for (const auto& [key, value] : headers) out << key << ": " << value << "\r\n";
    if (!contentType.empty()) out << "Content-Type: " << contentType << "\r\n";
    out << "Content-Length: " << body.size() << "\r\n";
    out << "Connection: close\r\n\r\n" << body;
    return out.str();
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string urlDecode(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '+') {
            out += ' ';
        } else if (text[i] == '%' && i + 2 < text.size() && hexValue(text[i + 1]) >= 0 &&
                   hexValue(text[i + 2]) >= 0) {
            out += static_cast<char>(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2]));
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

// dial_data bodies are key=value&...; render the safe ones as XML elements.
std::string renderDialData(const std::string& body) {
    std::string xml;
    std::stringstream pairs(body);
    std::string pair;
    while (std::getline(pairs, pair, '&')) {
        const std::size_t eq = pair.find('=');
        const std::string key = urlDecode(pair.substr(0, eq));
        const std::string value = eq == std::string::npos ? "" : urlDecode(pair.substr(eq + 1));
        if (key.empty() || key.size() > 64 ||
            !std::all_of(key.begin(), key.end(), [](unsigned char c) {
                return std::isalnum(c) || c == '_' || c == '-';
            }) ||
            !std::isalpha(static_cast<unsigned char>(key[0]))) {
            continue;
        }
        xml += "<" + key + ">" + DialServer::xmlEscape(value) + "</" + key + ">";
    }
    return xml;
}

bool isLoopback(const sockaddr_in& addr) {
    return (ntohl(addr.sin_addr.s_addr) >> 24) == 127;
}

} // namespace

// ---------------------------------------------------------------------------
// DialApplication defaults

bool DialApplication::allowsOrigin(const std::string& origin) const {
    // DIAL 2.1 section 6.6: native senders identify as package:/ios-app:;
    // web origins must be allow-listed per application.
    return startsWith(origin, "package:") || startsWith(origin, "ios-app:");
}

bool DialApplication::acceptsPayload(const std::string& payload) const {
    return std::all_of(payload.begin(), payload.end(),
                       [](unsigned char c) { return c >= 0x20 && c < 0x7f; });
}

// ---------------------------------------------------------------------------
// Pure helpers

std::optional<HttpRequest> DialServer::parseRequest(const std::string& raw) {
    const std::size_t headerEnd = raw.find("\r\n\r\n");
    if (headerEnd == std::string::npos) return std::nullopt;
    std::istringstream lines(raw.substr(0, headerEnd));
    std::string requestLine;
    if (!std::getline(lines, requestLine)) return std::nullopt;
    requestLine = trim(requestLine);
    HttpRequest request;
    std::istringstream parts(requestLine);
    std::string version;
    if (!(parts >> request.method >> request.target >> version)) return std::nullopt;
    if (!startsWith(version, "HTTP/1.") || request.target.empty() || request.target[0] != '/') {
        return std::nullopt;
    }
    std::string line;
    while (std::getline(lines, line)) {
        line = trim(line);
        if (line.empty()) continue;
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos || colon == 0) return std::nullopt;
        request.headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }
    request.body = raw.substr(headerEnd + 4);
    return request;
}

std::optional<std::string> DialServer::matchSearch(const std::string& datagram) {
    std::istringstream lines(datagram);
    std::string first;
    if (!std::getline(lines, first) || trim(first) != "M-SEARCH * HTTP/1.1") return std::nullopt;
    std::string man;
    std::string st;
    std::string line;
    while (std::getline(lines, line)) {
        line = trim(line);
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = lower(trim(line.substr(0, colon)));
        const std::string value = trim(line.substr(colon + 1));
        if (key == "man") man = value;
        else if (key == "st") st = value;
    }
    if (man != "\"ssdp:discover\"") return std::nullopt;
    if (st == kServiceType || st == kDeviceType || st == "upnp:rootdevice") return st;
    if (st == "ssdp:all") return std::string(kServiceType);
    return std::nullopt;
}

std::string DialServer::uuidFromDeviceId(const std::string& deviceId) {
    // Two FNV-1a passes give 128 stable bits; format as a version-5-looking UUID.
    auto fnv = [](const std::string& text, std::uint64_t seed) {
        std::uint64_t hash = seed;
        for (unsigned char c : text) {
            hash ^= c;
            hash *= 0x100000001b3ULL;
        }
        return hash;
    };
    const std::uint64_t a = fnv("dial:" + deviceId, 0xcbf29ce484222325ULL);
    const std::uint64_t b = fnv("dial2:" + deviceId, 0x84222325cbf29ce4ULL);
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%08x-%04x-5%03x-%04x-%012llx",
                  static_cast<unsigned>(a >> 32), static_cast<unsigned>((a >> 16) & 0xffff),
                  static_cast<unsigned>(a & 0x0fff),
                  static_cast<unsigned>(((b >> 48) & 0x3fff) | 0x8000),
                  static_cast<unsigned long long>(b & 0xffffffffffffULL));
    return buf;
}

std::string DialServer::xmlEscape(const std::string& text) {
    std::string out;
    for (char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default:
            if (static_cast<unsigned char>(c) >= 0x20 || c == '\t') out += c;
        }
    }
    return out;
}

bool DialServer::inSubnet(const std::string& address, const std::string& networkIpv4,
                          const std::string& netmask) {
    in_addr a{};
    in_addr n{};
    in_addr m{};
    if (inet_pton(AF_INET, address.c_str(), &a) != 1) return false;
    if ((ntohl(a.s_addr) >> 24) == 127) return true;
    if (inet_pton(AF_INET, networkIpv4.c_str(), &n) != 1 ||
        inet_pton(AF_INET, netmask.c_str(), &m) != 1) {
        return false;
    }
    return (a.s_addr & m.s_addr) == (n.s_addr & m.s_addr);
}

// ---------------------------------------------------------------------------
// Server

DialServer::~DialServer() { stop(); }

void DialServer::addApplication(std::shared_ptr<DialApplication> app) {
    std::lock_guard<std::mutex> lock(mutex_);
    apps_.push_back(std::move(app));
}

std::shared_ptr<DialApplication> DialServer::findApp(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& app : apps_) {
        if (app->name() == name) return app;
    }
    return nullptr;
}

std::string DialServer::baseUrl() const {
    return "http://" + options_.interfaceIpv4 + ":" + std::to_string(boundHttpPort_.load());
}

bool DialServer::start(const DialServerOptions& options, std::string* errorOut) {
    if (running_) return true;
    options_ = options;
    if (options_.uuid.empty()) options_.uuid = uuidFromDeviceId(options_.friendlyName);
    auto fail = [&](const std::string& what) {
        if (errorOut) *errorOut = what + ": " + std::strerror(errno);
        for (int* fd : {&udpFd_, &tcpFd_, &wakePipe_[0], &wakePipe_[1]}) {
            if (*fd >= 0) ::close(*fd);
            *fd = -1;
        }
        return false;
    };

    in_addr ifaceAddr{};
    if (inet_pton(AF_INET, options_.interfaceIpv4.c_str(), &ifaceAddr) != 1) {
        errno = EINVAL;
        return fail("invalid interface address '" + options_.interfaceIpv4 + "'");
    }

    tcpFd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (tcpFd_ < 0) return fail("socket(tcp)");
    int one = 1;
    ::setsockopt(tcpFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in httpAddr{};
    httpAddr.sin_family = AF_INET;
    httpAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    httpAddr.sin_port = htons(options_.httpPort);
    if (::bind(tcpFd_, reinterpret_cast<sockaddr*>(&httpAddr), sizeof(httpAddr)) < 0) {
        return fail("bind DIAL HTTP port " + std::to_string(options_.httpPort));
    }
    if (::listen(tcpFd_, 16) < 0) return fail("listen");
    socklen_t len = sizeof(httpAddr);
    ::getsockname(tcpFd_, reinterpret_cast<sockaddr*>(&httpAddr), &len);
    boundHttpPort_.store(ntohs(httpAddr.sin_port));

    udpFd_ = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (udpFd_ < 0) return fail("socket(udp)");
    ::setsockopt(udpFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    ::setsockopt(udpFd_, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
    sockaddr_in ssdpAddr{};
    ssdpAddr.sin_family = AF_INET;
    ssdpAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    ssdpAddr.sin_port = htons(options_.ssdpPort);
    if (::bind(udpFd_, reinterpret_cast<sockaddr*>(&ssdpAddr), sizeof(ssdpAddr)) < 0) {
        return fail("bind SSDP port " + std::to_string(options_.ssdpPort));
    }
    if (options_.joinMulticast) {
        ip_mreq mreq{};
        inet_pton(AF_INET, kSsdpGroup, &mreq.imr_multiaddr);
        mreq.imr_interface = ifaceAddr;
        if (::setsockopt(udpFd_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
            return fail("join SSDP multicast group");
        }
        ::setsockopt(udpFd_, IPPROTO_IP, IP_MULTICAST_IF, &ifaceAddr, sizeof(ifaceAddr));
        unsigned char ttl = 2;
        ::setsockopt(udpFd_, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    }
    if (::pipe2(wakePipe_, O_CLOEXEC | O_NONBLOCK) < 0) return fail("pipe");

    stopRequested_.store(false);
    running_.store(true);
    thread_ = std::thread([this] { run(); });
    platform::Logger::instance().info(
        "dial", "DIAL (smart-TV launch) server started",
        {{"location", baseUrl() + "/dd.xml"}, {"ssdp_port", std::to_string(options_.ssdpPort)}});
    return true;
}

void DialServer::stop() noexcept {
    if (!running_.exchange(false)) return;
    stopRequested_.store(true);
    if (wakePipe_[1] >= 0) {
        const char c = 'x';
        [[maybe_unused]] ssize_t n = ::write(wakePipe_[1], &c, 1);
    }
    if (thread_.joinable()) thread_.join();
    for (int* fd : {&udpFd_, &tcpFd_, &wakePipe_[0], &wakePipe_[1]}) {
        if (*fd >= 0) ::close(*fd);
        *fd = -1;
    }
    std::vector<std::shared_ptr<DialApplication>> apps;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        apps = apps_;
    }
    for (const auto& app : apps) app->stop();
}

void DialServer::run() {
    using Clock = std::chrono::steady_clock;
    if (options_.joinMulticast) sendNotify(udpFd_, true);
    auto nextNotify = Clock::now() + std::chrono::milliseconds(kNotifyIntervalMs);
    while (!stopRequested_) {
        pollfd fds[3] = {{udpFd_, POLLIN, 0}, {tcpFd_, POLLIN, 0}, {wakePipe_[0], POLLIN, 0}};
        const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(nextNotify - Clock::now());
        const int rc = ::poll(fds, 3, static_cast<int>(std::max<long long>(0, wait.count())));
        if (stopRequested_) break;
        if (rc < 0 && errno != EINTR) break;
        if (Clock::now() >= nextNotify) {
            if (options_.joinMulticast) sendNotify(udpFd_, true);
            nextNotify = Clock::now() + std::chrono::milliseconds(kNotifyIntervalMs);
        }
        if (rc <= 0) continue;
        if (fds[0].revents & POLLIN) answerSearch(udpFd_);
        if (fds[1].revents & POLLIN) {
            sockaddr_in peer{};
            socklen_t len = sizeof(peer);
            const int client = ::accept4(tcpFd_, reinterpret_cast<sockaddr*>(&peer), &len, SOCK_CLOEXEC);
            if (client >= 0) {
                serveConnection(client, isLoopback(peer));
                ::close(client);
            }
        }
    }
    if (options_.joinMulticast) sendNotify(udpFd_, false);
}

std::string DialServer::ssdpResponse(const std::string& st) const {
    const std::string usn = st == "upnp:rootdevice" || st == kDeviceType
                                ? "uuid:" + options_.uuid + "::" + st
                                : "uuid:" + options_.uuid + "::" + kServiceType;
    std::ostringstream out;
    out << "HTTP/1.1 200 OK\r\n"
        << "CACHE-CONTROL: max-age=1800\r\n"
        << "EXT:\r\n"
        << "LOCATION: " << baseUrl() << "/dd.xml\r\n"
        << "SERVER: Linux/6 UPnP/1.1 TitansCast/0.4\r\n"
        << "ST: " << st << "\r\n"
        << "USN: " << usn << "\r\n"
        << "BOOTID.UPNP.ORG: 1\r\n"
        << "CONFIGID.UPNP.ORG: 1\r\n\r\n";
    return out.str();
}

void DialServer::answerSearch(int udpFd) {
    char buffer[2048];
    sockaddr_in peer{};
    socklen_t len = sizeof(peer);
    const ssize_t n = ::recvfrom(udpFd, buffer, sizeof(buffer), MSG_DONTWAIT,
                                 reinterpret_cast<sockaddr*>(&peer), &len);
    if (n <= 0) return;
    char peerText[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &peer.sin_addr, peerText, sizeof(peerText));
    // Only answer our own subnet: SSDP replies must not become a reflector.
    if (!inSubnet(peerText, options_.interfaceIpv4, options_.interfaceNetmask)) return;
    const std::optional<std::string> st = matchSearch(std::string(buffer, static_cast<std::size_t>(n)));
    if (!st) return;

    static thread_local std::chrono::steady_clock::time_point windowStart{};
    static thread_local int repliesInWindow = 0;
    const auto now = std::chrono::steady_clock::now();
    if (now - windowStart > std::chrono::seconds(1)) {
        windowStart = now;
        repliesInWindow = 0;
    }
    if (++repliesInWindow > kMaxRepliesPerSecond) return;

    const std::string reply = ssdpResponse(*st);
    ::sendto(udpFd, reply.data(), reply.size(), MSG_DONTWAIT,
             reinterpret_cast<sockaddr*>(&peer), sizeof(peer));
    searches_.fetch_add(1);
}

void DialServer::sendNotify(int udpFd, bool alive) {
    sockaddr_in group{};
    group.sin_family = AF_INET;
    group.sin_port = htons(options_.ssdpPort);
    inet_pton(AF_INET, kSsdpGroup, &group.sin_addr);
    for (const char* nt : {"upnp:rootdevice", kDeviceType,
                           kServiceType}) {
        std::ostringstream out;
        out << "NOTIFY * HTTP/1.1\r\n"
            << "HOST: " << kSsdpGroup << ":" << options_.ssdpPort << "\r\n";
        if (alive) {
            out << "CACHE-CONTROL: max-age=1800\r\n"
                << "LOCATION: " << baseUrl() << "/dd.xml\r\n"
                << "SERVER: Linux/6 UPnP/1.1 TitansCast/0.4\r\n";
        }
        out << "NT: " << nt << "\r\n"
            << "NTS: " << (alive ? "ssdp:alive" : "ssdp:byebye") << "\r\n"
            << "USN: uuid:" << options_.uuid << "::" << nt << "\r\n"
            << "BOOTID.UPNP.ORG: 1\r\n"
            << "CONFIGID.UPNP.ORG: 1\r\n\r\n";
        const std::string message = out.str();
        ::sendto(udpFd, message.data(), message.size(), MSG_DONTWAIT,
                 reinterpret_cast<sockaddr*>(&group), sizeof(group));
    }
}

void DialServer::serveConnection(int clientFd, bool peerIsLoopback) {
    timeval tv{};
    tv.tv_sec = kConnectionTimeoutMs / 1000;
    tv.tv_usec = (kConnectionTimeoutMs % 1000) * 1000;
    ::setsockopt(clientFd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(clientFd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kConnectionTimeoutMs);

    std::string raw;
    std::size_t headerEnd = std::string::npos;
    std::size_t needed = 0;
    char buffer[2048];
    std::string reply;
    while (std::chrono::steady_clock::now() < deadline) {
        const ssize_t n = ::recv(clientFd, buffer, sizeof(buffer), 0);
        if (n <= 0) break;
        raw.append(buffer, static_cast<std::size_t>(n));
        if (headerEnd == std::string::npos) {
            headerEnd = raw.find("\r\n\r\n");
            if (headerEnd == std::string::npos) {
                if (raw.size() > kMaxHeaderBytes) {
                    reply = response(400, {});
                    break;
                }
                continue;
            }
            const std::optional<HttpRequest> head = parseRequest(raw.substr(0, headerEnd + 4));
            if (!head) {
                reply = response(400, {});
                break;
            }
            std::size_t length = 0;
            if (auto it = head->headers.find("content-length"); it != head->headers.end()) {
                try {
                    length = static_cast<std::size_t>(std::stoul(it->second));
                } catch (...) {
                    reply = response(400, {});
                    break;
                }
            }
            if (length > kMaxPayload) {
                reply = response(413, {});
                break;
            }
            needed = headerEnd + 4 + length;
        }
        if (raw.size() >= needed) break;
    }
    if (reply.empty()) {
        if (headerEnd == std::string::npos || raw.size() < needed) return; // timed out / closed
        raw.resize(needed);
        const std::optional<HttpRequest> request = parseRequest(raw);
        reply = request ? handle(*request, peerIsLoopback) : response(400, {});
    }
    std::size_t sent = 0;
    while (sent < reply.size()) {
        const ssize_t n = ::send(clientFd, reply.data() + sent, reply.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += static_cast<std::size_t>(n);
    }
}

std::string DialServer::deviceDescription() const {
    std::ostringstream xml;
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<root xmlns=\"urn:schemas-upnp-org:device-1-0\">\n"
        << "  <specVersion><major>1</major><minor>0</minor></specVersion>\n"
        << "  <device>\n"
        << "    <deviceType>" << kDeviceType << "</deviceType>\n"
        << "    <friendlyName>" << xmlEscape(options_.friendlyName) << "</friendlyName>\n"
        << "    <manufacturer>Titans</manufacturer>\n"
        << "    <modelName>Titans Cast</modelName>\n"
        << "    <UDN>uuid:" << options_.uuid << "</UDN>\n"
        << "    <serviceList>\n"
        << "      <service>\n"
        << "        <serviceType>" << kServiceType << "</serviceType>\n"
        << "        <serviceId>urn:dial-multiscreen-org:serviceId:dial</serviceId>\n"
        << "        <controlURL>/ssdp/notfound</controlURL>\n"
        << "        <eventSubURL>/ssdp/notfound</eventSubURL>\n"
        << "        <SCPDURL>/ssdp/notfound</SCPDURL>\n"
        << "      </service>\n"
        << "    </serviceList>\n"
        << "  </device>\n"
        << "</root>\n";
    return xml.str();
}

std::string DialServer::handle(const HttpRequest& request, bool peerIsLoopback) {
    std::string path = request.target.substr(0, request.target.find('?'));
    const std::string origin = request.headers.count("origin") ? request.headers.at("origin") : "";

    if (path == "/dd.xml" || path == "/ssdp/device-desc.xml") {
        if (request.method != "GET") return response(405, {{"Allow", "GET"}});
        return response(200, {{"Application-URL", baseUrl() + "/apps/"},
                              {"Access-Control-Expose-Headers", "Application-URL"}},
                        deviceDescription(), "text/xml; charset=\"utf-8\"");
    }

    const std::string prefix = "/apps/";
    if (!startsWith(path, prefix)) return response(404, {});
    std::string rest = path.substr(prefix.size());
    std::string sub;
    if (const std::size_t slash = rest.find('/'); slash != std::string::npos) {
        sub = rest.substr(slash + 1);
        rest = rest.substr(0, slash);
    }
    const std::shared_ptr<DialApplication> app = findApp(rest);
    if (!app) return response(404, {});
    const std::string appUrl = baseUrl() + "/apps/" + app->name();

    std::vector<std::pair<std::string, std::string>> cors;
    if (!origin.empty() && app->allowsOrigin(origin)) {
        cors = {{"Access-Control-Allow-Origin", origin},
                {"Access-Control-Expose-Headers", "Location"}};
    }
    if (request.method == "OPTIONS") {
        if (origin.empty() || !app->allowsOrigin(origin)) return response(403, {});
        cors.emplace_back("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
        cors.emplace_back("Access-Control-Allow-Headers", "Content-Type");
        return response(204, cors);
    }
    // Control requests from web pages must come from an allow-listed origin
    // (stops any web page on the LAN from launching apps on this PC).
    const bool originOk = origin.empty() || app->allowsOrigin(origin);

    if (sub.empty()) {
        if (request.method == "GET") {
            const bool running = app->isRunning();
            std::string additional;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (auto it = dialData_.find(app->name()); it != dialData_.end()) additional = it->second;
            }
            std::ostringstream xml;
            xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                << "<service xmlns=\"urn:dial-multiscreen-org:schemas:dial\" dialVer=\"2.1\">\n"
                << "  <name>" << xmlEscape(app->name()) << "</name>\n"
                << "  <options allowStop=\"true\"/>\n"
                << "  <state>" << (running ? "running" : "stopped") << "</state>\n";
            if (running) xml << "  <link rel=\"run\" href=\"run\"/>\n";
            xml << "  <additionalData>" << additional << "</additionalData>\n"
                << "</service>\n";
            return response(200, cors, xml.str(), "text/xml; charset=\"utf-8\"");
        }
        if (request.method == "POST") {
            if (!originOk) return response(403, {});
            if (request.body.size() > kMaxPayload) return response(413, cors);
            if (!app->acceptsPayload(request.body)) return response(400, cors);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                dialData_.erase(app->name());
            }
            std::string error;
            const DialApplication::LaunchResult result =
                app->launch(request.body,
                            "http://localhost:" + std::to_string(boundHttpPort_.load()) + "/apps/" +
                                app->name() + "/dial_data",
                            &error);
            if (result == DialApplication::LaunchResult::Failed) {
                platform::Logger::instance().warn("dial", "DIAL launch failed",
                                                  {{"app", app->name()}, {"error", error}});
                return response(503, cors);
            }
            launches_.fetch_add(1);
            platform::Logger::instance().info("dial", "DIAL launch", {{"app", app->name()}});
            auto headers = cors;
            headers.emplace_back("Location", appUrl + "/run");
            return response(result == DialApplication::LaunchResult::Started ? 201 : 200, headers);
        }
        return response(405, {{"Allow", "GET, POST, OPTIONS"}});
    }

    if (sub == "run") {
        if (request.method != "DELETE") return response(405, {{"Allow", "DELETE, OPTIONS"}});
        if (!originOk) return response(403, {});
        if (!app->isRunning()) return response(404, cors);
        app->stop();
        platform::Logger::instance().info("dial", "DIAL stop", {{"app", app->name()}});
        return response(200, cors);
    }

    if (sub == "dial_data") {
        if (request.method != "POST") return response(405, {{"Allow", "POST, OPTIONS"}});
        // DIAL 2.1 section 6.3: only the app running on this device may set it.
        if (!peerIsLoopback || !originOk) return response(403, {});
        if (request.body.size() > kMaxPayload) return response(413, cors);
        std::lock_guard<std::mutex> lock(mutex_);
        dialData_[app->name()] = renderDialData(request.body);
        return response(200, cors);
    }
    return response(404, {});
}

util::Json DialServer::status() const {
    util::Json result = util::Json::object();
    result["running"] = running_.load();
    result["port"] = static_cast<std::int64_t>(boundHttpPort_.load());
    result["searchesAnswered"] = static_cast<std::int64_t>(searches_.load());
    result["launches"] = static_cast<std::int64_t>(launches_.load());
    util::Json apps = util::Json::object();
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& app : apps_) apps[app->name()] = app->isRunning() ? "running" : "stopped";
    result["apps"] = apps;
    return result;
}

} // namespace titans::discovery
