#include "cast/authentication/CertManager.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdio>

#ifdef TITANS_HAVE_OPENSSL
#include <openssl/x509.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/evp.h>
#endif

namespace titans::cast {

CertManager::CertManager(std::string directory, std::string commonName)
    : directory_(std::move(directory)),
      commonName_(std::move(commonName)),
      certPath_(directory_ + "/receiver.crt"),
      keyPath_(directory_ + "/receiver.key") {}

const std::string& CertManager::certificatePath() const noexcept { return certPath_; }
const std::string& CertManager::privateKeyPath() const noexcept { return keyPath_; }

bool CertManager::ensureCertificate(std::string* errorOut) {
    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    if (ec) {
        if (errorOut) *errorOut = "Unable to create certificate directory";
        return false;
    }
    if (std::filesystem::exists(certPath_) && std::filesystem::exists(keyPath_)) return true;

#ifdef TITANS_HAVE_OPENSSL
    EVP_PKEY* pkey = EVP_PKEY_new();
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr);
    if (!pkey || !ctx || EVP_PKEY_keygen_init(ctx) <= 0 ||
        EVP_PKEY_CTX_set_rsa_keygen_bits(ctx, 2048) <= 0 ||
        EVP_PKEY_keygen(ctx, &pkey) <= 0) {
        EVP_PKEY_free(pkey);
        EVP_PKEY_CTX_free(ctx);
        if (errorOut) *errorOut = "OpenSSL RSA key generation failed";
        return false;
    }
    X509* cert = X509_new();
    if (!cert) {
        EVP_PKEY_free(pkey);
        EVP_PKEY_CTX_free(ctx);
        if (errorOut) *errorOut = "OpenSSL certificate allocation failed";
        return false;
    }
    X509_set_version(cert, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
    X509_gmtime_adj(X509_get_notBefore(cert), 0);
    X509_gmtime_adj(X509_get_notAfter(cert), 3650L * 24L * 60L * 60L);
    X509_set_pubkey(cert, pkey);
    // Build the name separately: OpenSSL 4 returns a const subject name.
    X509_NAME* name = X509_NAME_new();
    if (name) {
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                                   reinterpret_cast<const unsigned char*>(commonName_.c_str()),
                                   -1, -1, 0);
        X509_set_subject_name(cert, name);
        X509_set_issuer_name(cert, name);
        X509_NAME_free(name);
    }
    X509_sign(cert, pkey, EVP_sha256());

    FILE* certFile = std::fopen(certPath_.c_str(), "wb");
    // Create the key file 0600 up front so the key is never world-readable.
    const int keyFd = ::open(keyPath_.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE* keyFile = keyFd >= 0 ? ::fdopen(keyFd, "wb") : nullptr;
    if (keyFd >= 0 && !keyFile) ::close(keyFd);
    bool ok = certFile && keyFile &&
              PEM_write_X509(certFile, cert) &&
              PEM_write_PrivateKey(keyFile, pkey, nullptr, nullptr, 0, nullptr, nullptr);
    if (certFile) std::fclose(certFile);
    if (keyFile) std::fclose(keyFile);
    X509_free(cert);
    EVP_PKEY_free(pkey);
    EVP_PKEY_CTX_free(ctx);
    if (!ok) {
        if (errorOut) *errorOut = "Unable to write OpenSSL certificate";
        return false;
    }
#else
    {
        std::ofstream cert(certPath_, std::ios::binary | std::ios::trunc);
        cert << "-----BEGIN CERTIFICATE-----\n"
             << "TITANS-DETERMINISTIC-FALLBACK-CERTIFICATE\n"
             << "-----END CERTIFICATE-----\n";
        if (!cert.good()) {
            if (errorOut) *errorOut = "Unable to write fallback certificate";
            return false;
        }
    }
    {
        std::ofstream key(keyPath_, std::ios::binary | std::ios::trunc);
        key << "-----BEGIN PRIVATE KEY-----\n"
            << "TITANS-DETERMINISTIC-FALLBACK-KEY\n"
            << "-----END PRIVATE KEY-----\n";
        if (!key.good()) {
            if (errorOut) *errorOut = "Unable to write fallback private key";
            return false;
        }
    }
#endif
    ::chmod(keyPath_.c_str(), 0600);
    return true;
}

bool CertManager::loadCertificate(std::string* certOut, std::string* keyOut, std::string* errorOut) const {
    std::ifstream cert(certPath_, std::ios::binary);
    std::ifstream key(keyPath_, std::ios::binary);
    if (!cert.is_open() || !key.is_open()) {
        if (errorOut) *errorOut = "Certificate or private key is missing";
        return false;
    }
    std::ostringstream certBuf;
    std::ostringstream keyBuf;
    certBuf << cert.rdbuf();
    keyBuf << key.rdbuf();
    if (certOut) *certOut = certBuf.str();
    if (keyOut) *keyOut = keyBuf.str();
    return true;
}

} // namespace titans::cast
