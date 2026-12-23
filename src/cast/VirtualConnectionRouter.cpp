#include "cast/VirtualConnectionRouter.hpp"

namespace titans::cast {

std::string VirtualConnectionRouter::key(const std::string& sourceId,
                                         const std::string& destinationId,
                                         const std::string& namespaceName) const {
    return sourceId + "|" + destinationId + "|" + namespaceName;
}

bool VirtualConnectionRouter::connect(const std::string& sourceId,
                                      const std::string& destinationId,
                                      const std::string& namespaceName) {
    if (sourceId.empty() || destinationId.empty() || namespaceName.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    routes_[key(sourceId, destinationId, namespaceName)] = true;
    return true;
}

bool VirtualConnectionRouter::disconnect(const std::string& sourceId,
                                         const std::string& destinationId) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t removed = 0;
    for (auto it = routes_.begin(); it != routes_.end();) {
        if (it->first.rfind(sourceId + "|" + destinationId + "|", 0) == 0) {
            it = routes_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed > 0;
}

bool VirtualConnectionRouter::isConnected(const std::string& sourceId,
                                          const std::string& destinationId,
                                          const std::string& namespaceName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return routes_.find(key(sourceId, destinationId, namespaceName)) != routes_.end();
}

} // namespace titans::cast
