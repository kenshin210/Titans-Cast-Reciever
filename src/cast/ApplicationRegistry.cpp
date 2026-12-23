#include "cast/ApplicationRegistry.hpp"

namespace titans::cast {

ApplicationRegistry::ApplicationRegistry() {
    registerApplication({
        "0F5096E8",
        "Android Screen Mirroring",
        "android-mirror",
        {"urn:x-cast:com.google.cast.webrtc",
         "urn:x-cast:com.google.cast.cast-assembly",
         "urn:x-cast:com.google.cast.tp.heartbeat"}
    });
    registerApplication({
        "674A0243",
        "Chrome Cast Mirroring",
        "desktop-mirror",
        {"urn:x-cast:com.google.cast.webrtc",
         "urn:x-cast:com.google.cast.tp.heartbeat"}
    });
    registerApplication({
        "CC1AD845",
        "Default Media Receiver",
        "media",
        {"urn:x-cast:com.google.cast.media",
         "urn:x-cast:com.google.cast.tp.heartbeat"}
    });
}

void ApplicationRegistry::registerApplication(CastApplication application) {
    applications_[application.appId] = std::move(application);
}

std::optional<CastApplication> ApplicationRegistry::findById(
    const std::string& appId) const {
    auto it = applications_.find(appId);
    if (it == applications_.end()) return std::nullopt;
    return it->second;
}

std::vector<CastApplication> ApplicationRegistry::applications() const {
    std::vector<CastApplication> result;
    result.reserve(applications_.size());
    for (const auto& [id, application] : applications_) result.push_back(application);
    return result;
}

} // namespace titans::cast
