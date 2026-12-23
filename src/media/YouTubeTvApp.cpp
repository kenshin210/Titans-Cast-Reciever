#include "media/YouTubeTvApp.hpp"

#include "platform/logging/Logger.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace titans::media {

YouTubeTvApp::YouTubeTvApp(YouTubeTvOptions options) : options_(std::move(options)) {}

YouTubeTvApp::~YouTubeTvApp() { stop(); }

bool YouTubeTvApp::allowsOrigin(const std::string& origin) const {
    if (DialApplication::allowsOrigin(origin)) return true;
    // The TV page itself (it POSTs dial_data) and YouTube's own web senders.
    return origin == "https://www.youtube.com" || origin == "https://m.youtube.com" ||
           origin == "https://youtube.com";
}

bool YouTubeTvApp::acceptsPayload(const std::string& payload) const {
    // The phone sends URL-encoded parameters (pairingCode=...&v=...&t=...).
    // Only URL-safe characters are allowed so it cannot change the URL's
    // host or path, or smuggle a fragment.
    return std::all_of(payload.begin(), payload.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~' || c == '%' ||
               c == '&' || c == '=' || c == '+' || c == ',' || c == ':' || c == '*';
    });
}

std::string YouTubeTvApp::percentEncode(const std::string& text) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text) {
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0x0f];
        }
    }
    return out;
}

std::string YouTubeTvApp::launchUrl(const std::string& baseUrl, const std::string& payload,
                                    const std::string& additionalDataUrl) {
    std::string url = baseUrl + "?";
    if (!payload.empty()) url += payload + "&";
    url += "launch=dial";
    if (!additionalDataUrl.empty()) url += "&additionalDataUrl=" + percentEncode(additionalDataUrl);
    return url;
}

std::string YouTubeTvApp::userJs(const std::string& userAgent) {
    std::string ua;
    for (char c : userAgent) {
        if (c == '"' || c == '\\') ua += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) ua += c;
    }
    std::string js;
    auto pref = [&js](const std::string& key, const std::string& value) {
        js += "user_pref(\"" + key + "\", " + value + ");\n";
    };
    js += "// Written by Titans Cast for its YouTube TV window. Rewritten on every launch.\n";
    pref("general.useragent.override", "\"" + ua + "\"");
    pref("media.autoplay.default", "0");
    pref("media.autoplay.blocking_policy", "0");
    pref("full-screen-api.warning.timeout", "0");
    pref("browser.shell.checkDefaultBrowser", "false");
    pref("browser.aboutwelcome.enabled", "false");
    pref("browser.startup.homepage_override.mstone", "\"ignore\"");
    pref("startup.homepage_welcome_url", "\"\"");
    pref("startup.homepage_welcome_url.additional", "\"\"");
    pref("browser.sessionstore.resume_from_crash", "false");
    pref("browser.tabs.warnOnClose", "false");
    pref("datareporting.policy.dataSubmissionEnabled", "false");
    pref("toolkit.telemetry.reportingpolicy.firstRun", "false");
    pref("browser.translations.automaticallyPopup", "false");
    return js;
}

std::vector<std::string> YouTubeTvApp::browserArguments(const std::string& url) const {
    return {"--new-instance", "--profile", options_.profileDirectory.string(), "--kiosk", url};
}

bool YouTubeTvApp::writeProfile(std::string* errorOut) const {
    std::error_code ec;
    std::filesystem::create_directories(options_.profileDirectory, ec);
    if (ec) {
        if (errorOut) *errorOut = "cannot create " + options_.profileDirectory.string() + ": " + ec.message();
        return false;
    }
    std::filesystem::permissions(options_.profileDirectory, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, ec);
    std::ofstream out(options_.profileDirectory / "user.js", std::ios::trunc);
    out << userJs(options_.userAgent);
    if (!out) {
        if (errorOut) *errorOut = "cannot write user.js in " + options_.profileDirectory.string();
        return false;
    }
    return true;
}

discovery::DialApplication::LaunchResult YouTubeTvApp::launch(const std::string& payload,
                                                              const std::string& additionalDataUrl,
                                                              std::string* errorOut) {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool wasRunning = browser_.isRunning();
    // Same launch again (the phone re-checking): leave the TV page alone.
    if (wasRunning && payload == currentPayload_) return LaunchResult::AlreadyRunning;
    if (wasRunning) browser_.stop();
    if (!writeProfile(errorOut)) return LaunchResult::Failed;

    platform::ProcessSpec spec;
    spec.executable = options_.browserExecutable;
    spec.arguments = browserArguments(launchUrl(options_.baseUrl, payload, additionalDataUrl));
    spec.restartOnFailure = false; // closing the window ends the DIAL app
    if (!browser_.start(
            std::move(spec), [](const std::string& line) {
                platform::Logger::instance().debug("youtube-tv", line);
            },
            {}, errorOut)) {
        return LaunchResult::Failed;
    }
    currentPayload_ = payload;
    platform::Logger::instance().info("youtube-tv", "Opened YouTube TV for a DIAL launch",
                                      {{"pid", std::to_string(browser_.status().pid)}});
    return wasRunning ? LaunchResult::AlreadyRunning : LaunchResult::Started;
}

void YouTubeTvApp::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    browser_.stop();
    currentPayload_.clear();
}

bool YouTubeTvApp::isRunning() const { return browser_.isRunning(); }

} // namespace titans::media
