#pragma once

#include <mutex>
#include <string>
#include <unordered_map>

namespace titans::cast {

class VirtualConnectionRouter {
public:
    bool connect(const std::string& sourceId, const std::string& destinationId,
                 const std::string& namespaceName);
    bool disconnect(const std::string& sourceId, const std::string& destinationId);
    bool isConnected(const std::string& sourceId, const std::string& destinationId,
                     const std::string& namespaceName) const;

private:
    std::string key(const std::string& sourceId,
                    const std::string& destinationId,
                    const std::string& namespaceName) const;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, bool> routes_;
};

} // namespace titans::cast
