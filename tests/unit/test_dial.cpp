#include "discovery/DialServer.hpp"
#include "media/YouTubeTvApp.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <thread>

using titans::discovery::DialApplication;
using titans::discovery::DialServer;
using titans::discovery::DialServerOptions;
using titans::discovery::HttpRequest;
using titans::media::YouTubeTvApp;
using titans::media::YouTubeTvOptions;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

int failures = 0;
#define CHECK(cond)                                                                   \
    do {                                                                              \
        if (!(cond)) {                                                                \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                               \
        }                                                                             \
    } while (0)

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

int statusCode(const std::string& response) {
    if (response.size() < 12) return -1;
    return std::stoi(response.substr(9, 3));
}

class FakeApp final : public DialApplication {
public:
    std::string name() const override { return "YouTube"; }
    LaunchResult launch(const std::string& payload, const std::string& dataUrl,
                        std::string* errorOut) override {
        if (fail) {
            if (errorOut) *errorOut = "fake";
            return LaunchResult::Failed;
        }
        lastPayload = payload;
        lastDataUrl = dataUrl;
        ++launches;
        const bool was = running;
        running = true;
        return was ? LaunchResult::AlreadyRunning : LaunchResult::Started;
    }
    void stop() override {
        running = false;
        ++stops;
    }
    bool isRunning() const override { return running; }

    std::atomic_bool running{false};
    bool fail = false;
    int launches = 0;
    int stops = 0;
    std::string lastPayload;
    std::string lastDataUrl;
};

HttpRequest req(const std::string& method, const std::string& target, const std::string& body = {},
                const std::string& origin = {}) {
    HttpRequest r;
    r.method = method;
    r.target = target;
    r.body = body;
    if (!origin.empty()) r.headers["origin"] = origin;
    return r;
}

void testSearchMatching() {
    const std::string dial =
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\n"
        "ST: urn:dial-multiscreen-org:service:dial:1\r\nUSER-AGENT: Android/14\r\n\r\n";
    CHECK(DialServer::matchSearch(dial).value_or("") == DialServer::kServiceType);
    std::string all = dial;
    all.replace(all.find("urn:dial-multiscreen-org:service:dial:1"),
                std::string("urn:dial-multiscreen-org:service:dial:1").size(), "ssdp:all");
    CHECK(DialServer::matchSearch(all).value_or("") == DialServer::kServiceType);
    std::string lowerKeys = "M-SEARCH * HTTP/1.1\r\nman: \"ssdp:discover\"\r\nst: upnp:rootdevice\r\n\r\n";
    CHECK(DialServer::matchSearch(lowerKeys).value_or("") == "upnp:rootdevice");
    CHECK(!DialServer::matchSearch("M-SEARCH * HTTP/1.1\r\nMAN: \"ssdp:discover\"\r\n"
                                   "ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n\r\n"));
    CHECK(!DialServer::matchSearch("M-SEARCH * HTTP/1.1\r\nST: ssdp:all\r\n\r\n")); // no MAN
    CHECK(!DialServer::matchSearch("NOTIFY * HTTP/1.1\r\nNT: upnp:rootdevice\r\n\r\n"));
    CHECK(!DialServer::matchSearch(""));
}

void testHelpers() {
    auto parsed = DialServer::parseRequest(
        "POST /apps/YouTube?x=1 HTTP/1.1\r\nHost: a\r\nContent-Type: text/plain\r\n"
        "Origin:  package:com.google.android.youtube \r\nContent-Length: 5\r\n\r\nhello");
    CHECK(parsed && parsed->method == "POST" && parsed->target == "/apps/YouTube?x=1");
    CHECK(parsed && parsed->headers.at("origin") == "package:com.google.android.youtube");
    CHECK(parsed && parsed->body == "hello");
    CHECK(!DialServer::parseRequest("GET / HTTP/1.1\r\n"));          // incomplete
    CHECK(!DialServer::parseRequest("GET nope HTTP/1.1\r\n\r\n"));    // not a path
    CHECK(!DialServer::parseRequest("GET / SPDY/3\r\n\r\n"));

    CHECK(DialServer::inSubnet("192.168.1.50", "192.168.1.2", "255.255.255.0"));
    CHECK(!DialServer::inSubnet("192.168.2.50", "192.168.1.2", "255.255.255.0"));
    CHECK(DialServer::inSubnet("127.0.0.1", "192.168.1.2", "255.255.255.0"));
    CHECK(!DialServer::inSubnet("8.8.8.8", "10.0.0.1", ""));

    const std::string a = DialServer::uuidFromDeviceId("titans-0123");
    CHECK(a == DialServer::uuidFromDeviceId("titans-0123"));
    CHECK(a != DialServer::uuidFromDeviceId("titans-0124"));
    CHECK(a.size() == 36 && a[8] == '-' && a[13] == '-' && a[14] == '5' && a[18] == '-' && a[23] == '-');

    CHECK(DialServer::xmlEscape("Tom & <Jerry> \"x\"") == "Tom &amp; &lt;Jerry&gt; &quot;x&quot;");
}

void testHandleRoutes() {
    DialServer server; // not started: handle() is pure apart from the app
    auto app = std::make_shared<FakeApp>();
    server.addApplication(app);

    std::string r = server.handle(req("GET", "/dd.xml"), false);
    CHECK(statusCode(r) == 200);
    CHECK(contains(r, "Application-URL: http://"));
    CHECK(contains(r, "/apps/\r\n"));
    CHECK(contains(r, "urn:dial-multiscreen-org:device:dial:1"));
    CHECK(statusCode(server.handle(req("POST", "/dd.xml"), false)) == 405);

    r = server.handle(req("GET", "/apps/YouTube"), false);
    CHECK(statusCode(r) == 200 && contains(r, "<state>stopped</state>") && !contains(r, "rel=\"run\""));
    CHECK(statusCode(server.handle(req("GET", "/apps/Netflix"), false)) == 404);
    CHECK(statusCode(server.handle(req("GET", "/nothing"), false)) == 404);

    // Web pages on other origins must not launch apps.
    CHECK(statusCode(server.handle(req("POST", "/apps/YouTube", "v=1", "https://evil.example"), false)) == 403);
    CHECK(statusCode(server.handle(req("POST", "/apps/YouTube", "v=1", "null"), false)) == 403);
    CHECK(app->launches == 0);

    r = server.handle(req("POST", "/apps/YouTube", "pairingCode=abc&v=dQw4w9WgXcQ&t=0"), false);
    CHECK(statusCode(r) == 201);
    CHECK(contains(r, "Location: http://") && contains(r, "/apps/YouTube/run\r\n"));
    CHECK(app->lastPayload == "pairingCode=abc&v=dQw4w9WgXcQ&t=0");
    CHECK(contains(app->lastDataUrl, "http://localhost:") && contains(app->lastDataUrl, "/apps/YouTube/dial_data"));
    r = server.handle(req("GET", "/apps/YouTube"), false);
    CHECK(contains(r, "<state>running</state>") && contains(r, "<link rel=\"run\" href=\"run\"/>"));

    // Already running: 200, native app origin allowed.
    CHECK(statusCode(server.handle(req("POST", "/apps/YouTube", "v=2", "package:com.google.android.youtube"), false)) == 200);

    // Too large / bad characters.
    CHECK(statusCode(server.handle(req("POST", "/apps/YouTube", std::string(5000, 'a')), false)) == 413);
    CHECK(statusCode(server.handle(req("POST", "/apps/YouTube", "a=\x01"), false)) == 400);

    // dial_data: only from this machine.
    CHECK(statusCode(server.handle(req("POST", "/apps/YouTube/dial_data", "screenId=s1"), false)) == 403);
    CHECK(statusCode(server.handle(req("POST", "/apps/YouTube/dial_data", "screenId=s%3C1&bad%20key=x&2x=y"), true)) == 200);
    r = server.handle(req("GET", "/apps/YouTube"), false);
    CHECK(contains(r, "<additionalData><screenId>s&lt;1</screenId></additionalData>"));

    // CORS preflight from YouTube's own origin isn't allowed for the base
    // class (package:/ios-app: only), so it is refused.
    CHECK(statusCode(server.handle(req("OPTIONS", "/apps/YouTube", "", "https://www.youtube.com"), false)) == 403);
    r = server.handle(req("OPTIONS", "/apps/YouTube", "", "package:x"), false);
    CHECK(statusCode(r) == 204 && contains(r, "Access-Control-Allow-Origin: package:x"));

    CHECK(statusCode(server.handle(req("DELETE", "/apps/YouTube/run", "", "https://evil.example"), false)) == 403);
    CHECK(statusCode(server.handle(req("DELETE", "/apps/YouTube/run"), false)) == 200);
    CHECK(!app->running && app->stops == 1);
    CHECK(statusCode(server.handle(req("DELETE", "/apps/YouTube/run"), false)) == 404);
    CHECK(statusCode(server.handle(req("GET", "/apps/YouTube/run"), false)) == 405);

    app->fail = true;
    CHECK(statusCode(server.handle(req("POST", "/apps/YouTube", "v=3"), false)) == 503);
}

void testYouTubeHelpers() {
    YouTubeTvOptions options;
    options.profileDirectory = "/p";
    YouTubeTvApp app(options);
    CHECK(app.acceptsPayload("pairingCode=4f1a-9c&v=dQw4w9WgXcQ&t=12.5&theme=cl&remoteName=Pixel%207"));
    CHECK(app.acceptsPayload(""));
    CHECK(!app.acceptsPayload("v=1#frag"));
    CHECK(!app.acceptsPayload("v=1 2"));
    CHECK(!app.acceptsPayload("x=@evil.example/"));
    CHECK(!app.acceptsPayload("v=\"x\""));
    CHECK(app.allowsOrigin("package:com.google.android.youtube"));
    CHECK(app.allowsOrigin("https://www.youtube.com"));
    CHECK(!app.allowsOrigin("https://www.youtube.com.evil.example"));
    CHECK(!app.allowsOrigin("http://www.youtube.com"));

    CHECK(YouTubeTvApp::launchUrl("https://www.youtube.com/tv", "pairingCode=a&v=b",
                                  "http://localhost:56789/apps/YouTube/dial_data") ==
          "https://www.youtube.com/tv?pairingCode=a&v=b&launch=dial&additionalDataUrl="
          "http%3A%2F%2Flocalhost%3A56789%2Fapps%2FYouTube%2Fdial_data");
    CHECK(YouTubeTvApp::launchUrl("https://www.youtube.com/tv", "", "") ==
          "https://www.youtube.com/tv?launch=dial");

    const std::string js = YouTubeTvApp::userJs("TV \"quoted\" \\ agent\n");
    CHECK(contains(js, "user_pref(\"general.useragent.override\", \"TV \\\"quoted\\\" \\\\ agent\");"));
    CHECK(contains(js, "user_pref(\"media.autoplay.default\", 0);"));

    const auto args = app.browserArguments("https://www.youtube.com/tv?launch=dial");
    CHECK(args.size() == 5 && args[0] == "--new-instance" && args[2] == "/p" && args[3] == "--kiosk");
}

void testYouTubeLaunchesBrowser() {
    const fs::path dir = fs::temp_directory_path() /
                         ("titans-dial-test-" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path fakeBrowser = dir / "fake-firefox";
    const fs::path argsFile = dir / "args.txt";
    {
        std::ofstream script(fakeBrowser);
        script << "#!/bin/sh\nprintf '%s\\n' \"$@\" > '" << argsFile.string() << ".tmp'\n"
               << "mv '" << argsFile.string() << ".tmp' '" << argsFile.string() << "'\n"
               << "exec sleep 30\n";
    }
    fs::permissions(fakeBrowser, fs::perms::owner_all);

    YouTubeTvOptions options;
    options.browserExecutable = fakeBrowser.string();
    options.profileDirectory = dir / "profile";
    YouTubeTvApp app(options);
    std::string error;
    CHECK(app.launch("pairingCode=p1&v=abc", "http://localhost:1/apps/YouTube/dial_data", &error) ==
          DialApplication::LaunchResult::Started);
    CHECK(app.isRunning());
    for (int i = 0; i < 100 && !fs::exists(argsFile); ++i) std::this_thread::sleep_for(20ms);
    std::ifstream in(argsFile);
    std::stringstream got;
    got << in.rdbuf();
    CHECK(contains(got.str(), "--kiosk\nhttps://www.youtube.com/tv?pairingCode=p1&v=abc&launch=dial&additionalDataUrl="));
    CHECK(contains(got.str(), "--profile\n" + (dir / "profile").string() + "\n"));
    CHECK(fs::exists(dir / "profile" / "user.js"));
    CHECK((fs::status(dir / "profile").permissions() & fs::perms::others_all) == fs::perms::none);

    // Same payload again: left alone. New payload: relaunched.
    CHECK(app.launch("pairingCode=p1&v=abc", "", &error) == DialApplication::LaunchResult::AlreadyRunning);
    fs::remove(argsFile);
    CHECK(app.launch("pairingCode=p2", "", &error) == DialApplication::LaunchResult::AlreadyRunning);
    for (int i = 0; i < 100 && !fs::exists(argsFile); ++i) std::this_thread::sleep_for(20ms);
    std::ifstream in2(argsFile);
    std::stringstream got2;
    got2 << in2.rdbuf();
    CHECK(contains(got2.str(), "tv?pairingCode=p2&launch=dial"));

    app.stop();
    CHECK(!app.isRunning());
    fs::remove_all(dir);
}

std::string httpExchange(std::uint16_t port, const std::string& request) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return {};
    }
    ::send(fd, request.data(), request.size(), MSG_NOSIGNAL);
    std::string out;
    char buf[4096];
    ssize_t n;
    while ((n = ::recv(fd, buf, sizeof(buf), 0)) > 0) out.append(buf, static_cast<std::size_t>(n));
    ::close(fd);
    return out;
}

void testLiveServer() {
    std::mt19937 rng(static_cast<unsigned>(::getpid()));
    const auto ssdpPort = static_cast<std::uint16_t>(40000 + rng() % 20000);

    DialServer server;
    auto app = std::make_shared<FakeApp>();
    server.addApplication(app);
    DialServerOptions options;
    options.friendlyName = "Test <TV>";
    options.uuid = DialServer::uuidFromDeviceId("test");
    options.interfaceIpv4 = "127.0.0.1";
    options.interfaceNetmask = "255.0.0.0";
    options.httpPort = 0;
    options.ssdpPort = ssdpPort;
    options.joinMulticast = false;
    std::string error;
    if (!server.start(options, &error)) {
        std::cerr << "live server start failed: " << error << "\n";
        ++failures;
        return;
    }
    const std::uint16_t port = server.httpPort();
    CHECK(port != 0);

    // SSDP M-SEARCH -> unicast reply with LOCATION.
    const int udp = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(ssdpPort);
    inet_pton(AF_INET, "127.0.0.1", &dest.sin_addr);
    const std::string search =
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\n"
        "ST: urn:dial-multiscreen-org:service:dial:1\r\n\r\n";
    ::sendto(udp, search.data(), search.size(), 0, reinterpret_cast<sockaddr*>(&dest), sizeof(dest));
    pollfd pfd{udp, POLLIN, 0};
    std::string reply;
    if (::poll(&pfd, 1, 2000) == 1) {
        char buf[2048];
        const ssize_t n = ::recv(udp, buf, sizeof(buf), 0);
        if (n > 0) reply.assign(buf, static_cast<std::size_t>(n));
    }
    ::close(udp);
    CHECK(contains(reply, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(reply, "LOCATION: http://127.0.0.1:" + std::to_string(port) + "/dd.xml\r\n"));
    CHECK(contains(reply, "ST: urn:dial-multiscreen-org:service:dial:1\r\n"));
    CHECK(contains(reply, "USN: uuid:" + options.uuid + "::urn:dial-multiscreen-org:service:dial:1\r\n"));

    std::string r = httpExchange(port, "GET /dd.xml HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(statusCode(r) == 200);
    CHECK(contains(r, "Application-URL: http://127.0.0.1:" + std::to_string(port) + "/apps/\r\n"));
    CHECK(contains(r, "<friendlyName>Test &lt;TV&gt;</friendlyName>"));

    r = httpExchange(port, "POST /apps/YouTube HTTP/1.1\r\nHost: x\r\nContent-Type: text/plain\r\n"
                           "Content-Length: 22\r\n\r\npairingCode=zz&v=abc12");
    CHECK(statusCode(r) == 201);
    CHECK(app->lastPayload == "pairingCode=zz&v=abc12");

    r = httpExchange(port, "POST /apps/YouTube HTTP/1.1\r\nContent-Length: 99999\r\n\r\n");
    CHECK(statusCode(r) == 413);
    r = httpExchange(port, "garbage\r\n\r\n");
    CHECK(statusCode(r) == 400);
    // A client that never finishes its headers is dropped, and the server keeps serving.
    const auto t0 = std::chrono::steady_clock::now();
    r = httpExchange(port, "GET /dd.xml HTTP/1.1\r\n");
    CHECK(r.empty() && std::chrono::steady_clock::now() - t0 < 5s);
    r = httpExchange(port, "DELETE /apps/YouTube/run HTTP/1.1\r\n\r\n");
    CHECK(statusCode(r) == 200 && !app->running);

    CHECK(server.status().at("launches").asInt() == 1);
    CHECK(server.status().at("searchesAnswered").asInt() == 1);
    server.stop();
    CHECK(!server.isRunning());
    CHECK(httpExchange(port, "GET /dd.xml HTTP/1.1\r\n\r\n").empty());
}

} // namespace

int main() {
    testSearchMatching();
    testHelpers();
    testHandleRoutes();
    testYouTubeHelpers();
    testYouTubeLaunchesBrowser();
    testLiveServer();
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "[PASS] DIAL server and YouTube TV app tests\n";
    return 0;
}
