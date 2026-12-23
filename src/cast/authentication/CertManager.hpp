#pragma once

#include <chrono>
#include <optional>
#include <string>

namespace titans::cast {

class CertManager {
public:
    CertManager(std::string directory, std::string commonName = "Titans-Cast-Receiver");

    bool ensureCertificate(std::string* errorOut = nullptr);
    bool loadCertificate(std::string* certOut, std::string* keyOut, std::string* errorOut = nullptr) const;
    const std::string& certificatePath() const noexcept;
    const std::string& privateKeyPath() const noexcept;

private:
    std::string directory_;
    std::string commonName_;
    std::string certPath_;
    std::string keyPath_;
};

} // namespace titans::cast
