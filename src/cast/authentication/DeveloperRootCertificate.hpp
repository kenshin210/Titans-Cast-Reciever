#pragma once

#include <chrono>
#include <optional>
#include <string>

namespace titans::cast {

// A self-signed Cast "developer root" CA certificate + RSA key, in the form the
// Open Screen cast_receiver expects for its -d/-p flags. The receiver derives
// short-lived intermediate/device/TLS certificates from it at each launch.
// Chrome trusts receivers signed by it when started with
//   --cast-developer-certificate-path=<certificatePath>
// Open Screen's own `cast_receiver -g` makes a root that expires after 3 days;
// this one is long-lived so the Chrome flag keeps working.
struct DeveloperRootCertificate {
    std::string certificatePath;
    std::string privateKeyPath;
    std::chrono::system_clock::time_point notAfter{};
    bool regenerated = false; // true if this call created a new certificate
};

class DeveloperRootCertificateManager {
public:
    static constexpr const char* kCertificateFile = "cast-developer-root.crt";
    static constexpr const char* kPrivateKeyFile = "cast-developer-root.key";

    explicit DeveloperRootCertificateManager(
        std::string directory,
        std::chrono::hours validity = std::chrono::hours(24 * 365),
        std::chrono::hours renewBefore = std::chrono::hours(24 * 30));

    // Returns the existing certificate if it is valid for longer than
    // renewBefore and matches its key; otherwise generates a new pair.
    std::optional<DeveloperRootCertificate> ensure(std::string* errorOut = nullptr);

    [[nodiscard]] std::string certificatePath() const;
    [[nodiscard]] std::string privateKeyPath() const;

private:
    std::optional<DeveloperRootCertificate> loadExisting() const;
    bool generate(std::string* errorOut) const;

    std::string directory_;
    std::chrono::hours validity_;
    std::chrono::hours renewBefore_;
};

// Writes data to path atomically, creating it with the given mode so secrets
// are never readable by others, even briefly.
bool writeFileWithMode(const std::string& path, const std::string& data,
                       unsigned int mode, std::string* errorOut = nullptr);

} // namespace titans::cast
