#pragma once

// DIAL "YouTube" application: when the YouTube phone app casts to this PC over
// DIAL, open YouTube's TV interface (youtube.com/tv) full-screen in a
// dedicated Firefox profile that identifies as a TV. The launch parameters
// (pairingCode etc.) are passed through so the phone pairs automatically.

#include "discovery/DialServer.hpp"
#include "platform/process/ProcessManager.hpp"

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace titans::media {

struct YouTubeTvOptions {
    std::string browserExecutable;      // resolved Firefox path
    std::filesystem::path profileDirectory;
    // Cobalt (the YouTube TV runtime) user agent: youtube.com/tv only serves
    // its TV interface to TV-like browsers.
    std::string userAgent =
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
        "Chrome/120.0.0.0 Safari/537.36 Cobalt/25.lts.30.1034943-gold (unlike Gecko), "
        "Unknown_TV_Unknown_0/Unknown (Unknown, Unknown)";
    std::string baseUrl = "https://www.youtube.com/tv";
};

class YouTubeTvApp final : public discovery::DialApplication {
public:
    explicit YouTubeTvApp(YouTubeTvOptions options);
    ~YouTubeTvApp() override;

    [[nodiscard]] std::string name() const override { return "YouTube"; }
    LaunchResult launch(const std::string& payload, const std::string& additionalDataUrl,
                        std::string* errorOut) override;
    void stop() override;
    [[nodiscard]] bool isRunning() const override;
    [[nodiscard]] bool allowsOrigin(const std::string& origin) const override;
    [[nodiscard]] bool acceptsPayload(const std::string& payload) const override;

    // ---- pure helpers (unit-tested) ----
    static std::string launchUrl(const std::string& baseUrl, const std::string& payload,
                                 const std::string& additionalDataUrl);
    static std::string percentEncode(const std::string& text);
    static std::string userJs(const std::string& userAgent);
    std::vector<std::string> browserArguments(const std::string& url) const;

private:
    bool writeProfile(std::string* errorOut) const;

    YouTubeTvOptions options_;
    mutable std::mutex mutex_;
    platform::ProcessManager browser_;
    std::string currentPayload_;
};

} // namespace titans::media
