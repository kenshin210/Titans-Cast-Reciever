#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace titans::cast {

struct CastApplication {
    std::string appId;
    std::string name;
    std::string mode;
    std::vector<std::string> namespaces;
};

class ApplicationRegistry {
public:
    ApplicationRegistry();
    void registerApplication(CastApplication application);
    [[nodiscard]] std::optional<CastApplication> findById(
        const std::string& appId) const;
    [[nodiscard]] std::vector<CastApplication> applications() const;

private:
    std::unordered_map<std::string, CastApplication> applications_;
};

} // namespace titans::cast
