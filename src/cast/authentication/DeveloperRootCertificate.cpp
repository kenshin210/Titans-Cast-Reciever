#include "cast/authentication/DeveloperRootCertificate.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>

#ifdef TITANS_HAVE_OPENSSL
#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#endif

namespace titans::cast {

bool writeFileWithMode(const std::string& path, const std::string& data,
                       unsigned int mode, std::string* errorOut) {
    const std::string tmp = path + ".tmp." + std::to_string(::getpid());
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                    static_cast<mode_t>(mode));
    if (fd < 0) {
        if (errorOut) *errorOut = "Unable to create " + tmp + ": " + std::strerror(errno);
        return false;
    }
    ::fchmod(fd, static_cast<mode_t>(mode)); // in case umask was stricter/looser
    std::size_t written = 0;
    while (written < data.size()) {
        ssize_t n = ::write(fd, data.data() + written, data.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errorOut) *errorOut = "Unable to write " + tmp + ": " + std::strerror(errno);
            ::close(fd);
            ::unlink(tmp.c_str());
            return false;
        }
        written += static_cast<std::size_t>(n);
    }
    if (::fsync(fd) != 0 || ::close(fd) != 0) {
        if (errorOut) *errorOut = "Unable to flush " + tmp;
        ::unlink(tmp.c_str());
        return false;
    }
    if (::rename(tmp.c_str(), path.c_str()) != 0) {
        if (errorOut) *errorOut = "Unable to replace " + path + ": " + std::strerror(errno);
        ::unlink(tmp.c_str());
        return false;
    }
    return true;
}

DeveloperRootCertificateManager::DeveloperRootCertificateManager(
    std::string directory, std::chrono::hours validity, std::chrono::hours renewBefore)
    : directory_(std::move(directory)), validity_(validity), renewBefore_(renewBefore) {}

std::string DeveloperRootCertificateManager::certificatePath() const {
    return directory_ + "/" + kCertificateFile;
}

std::string DeveloperRootCertificateManager::privateKeyPath() const {
    return directory_ + "/" + kPrivateKeyFile;
}

#ifdef TITANS_HAVE_OPENSSL

namespace {

struct FileCloser { void operator()(FILE* f) const noexcept { if (f) std::fclose(f); } };
using FilePtr = std::unique_ptr<FILE, FileCloser>;
struct X509Free { void operator()(X509* p) const noexcept { X509_free(p); } };
struct PkeyFree { void operator()(EVP_PKEY* p) const noexcept { EVP_PKEY_free(p); } };
struct PkeyCtxFree { void operator()(EVP_PKEY_CTX* p) const noexcept { EVP_PKEY_CTX_free(p); } };
struct BioFree { void operator()(BIO* p) const noexcept { BIO_free(p); } };
struct NameFree { void operator()(X509_NAME* p) const noexcept { X509_NAME_free(p); } };
struct ExtFree { void operator()(X509_EXTENSION* p) const noexcept { X509_EXTENSION_free(p); } };

std::string bioToString(BIO* bio) {
    char* data = nullptr;
    long len = BIO_get_mem_data(bio, &data);
    return len > 0 ? std::string(data, static_cast<std::size_t>(len)) : std::string{};
}

bool addExtension(X509* cert, int nid, const char* value) {
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, cert, cert, nullptr, nullptr, 0);
    std::unique_ptr<X509_EXTENSION, ExtFree> ext(
        X509V3_EXT_conf_nid(nullptr, &ctx, nid, value));
    return ext && X509_add_ext(cert, ext.get(), -1) == 1;
}

} // namespace

std::optional<DeveloperRootCertificate> DeveloperRootCertificateManager::loadExisting() const {
    FilePtr certFile(std::fopen(certificatePath().c_str(), "rb"));
    FilePtr keyFile(std::fopen(privateKeyPath().c_str(), "rb"));
    if (!certFile || !keyFile) return std::nullopt;
    std::unique_ptr<X509, X509Free> cert(PEM_read_X509(certFile.get(), nullptr, nullptr, nullptr));
    std::unique_ptr<EVP_PKEY, PkeyFree> key(PEM_read_PrivateKey(keyFile.get(), nullptr, nullptr, nullptr));
    if (!cert || !key || X509_check_private_key(cert.get(), key.get()) != 1) return std::nullopt;
    if (X509_check_ca(cert.get()) == 0) return std::nullopt;

    struct tm notAfterTm {};
    if (ASN1_TIME_to_tm(X509_get0_notAfter(cert.get()), &notAfterTm) != 1) return std::nullopt;
    const std::time_t notAfter = ::timegm(&notAfterTm);
    DeveloperRootCertificate info;
    info.certificatePath = certificatePath();
    info.privateKeyPath = privateKeyPath();
    info.notAfter = std::chrono::system_clock::from_time_t(notAfter);
    return info;
}

bool DeveloperRootCertificateManager::generate(std::string* errorOut) const {
    auto fail = [&](const char* what) {
        if (errorOut) *errorOut = std::string("Developer certificate generation failed: ") + what;
        return false;
    };

    std::unique_ptr<EVP_PKEY_CTX, PkeyCtxFree> ctx(EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr));
    EVP_PKEY* rawKey = nullptr;
    if (!ctx || EVP_PKEY_keygen_init(ctx.get()) <= 0 ||
        EVP_PKEY_CTX_set_rsa_keygen_bits(ctx.get(), 2048) <= 0 ||
        EVP_PKEY_keygen(ctx.get(), &rawKey) <= 0) {
        return fail("RSA key generation");
    }
    std::unique_ptr<EVP_PKEY, PkeyFree> key(rawKey);

    std::unique_ptr<X509, X509Free> cert(X509_new());
    if (!cert || X509_set_version(cert.get(), 2) != 1) return fail("certificate allocation");

    // Random positive 63-bit serial so regenerated roots never collide.
    unsigned char serialBytes[8];
    if (RAND_bytes(serialBytes, sizeof(serialBytes)) != 1) return fail("serial number");
    serialBytes[0] &= 0x7f;
    BIGNUM* serialBn = BN_bin2bn(serialBytes, sizeof(serialBytes), nullptr);
    if (!serialBn) return fail("serial number");
    const bool serialOk = BN_to_ASN1_INTEGER(serialBn, X509_get_serialNumber(cert.get())) != nullptr;
    BN_free(serialBn);
    if (!serialOk) return fail("serial number");

    const long validitySeconds = static_cast<long>(
        std::chrono::duration_cast<std::chrono::seconds>(validity_).count());
    if (!X509_gmtime_adj(X509_getm_notBefore(cert.get()), -60 * 60) || // tolerate clock skew
        !X509_gmtime_adj(X509_getm_notAfter(cert.get()), validitySeconds)) {
        return fail("validity period");
    }

    std::unique_ptr<X509_NAME, NameFree> name(X509_NAME_new());
    if (!name ||
        X509_NAME_add_entry_by_txt(name.get(), "CN", MBSTRING_ASC,
                                   reinterpret_cast<const unsigned char*>("Titans Cast Developer Root CA"),
                                   -1, -1, 0) != 1 ||
        X509_set_subject_name(cert.get(), name.get()) != 1 ||
        X509_set_issuer_name(cert.get(), name.get()) != 1 ||
        X509_set_pubkey(cert.get(), key.get()) != 1) {
        return fail("subject/public key");
    }
    // Same extensions Open Screen puts on its generated root.
    if (!addExtension(cert.get(), NID_basic_constraints, "critical,CA:TRUE") ||
        !addExtension(cert.get(), NID_key_usage, "digitalSignature,keyCertSign")) {
        return fail("extensions");
    }
    if (X509_sign(cert.get(), key.get(), EVP_sha256()) <= 0) return fail("signing");

    std::unique_ptr<BIO, BioFree> certBio(BIO_new(BIO_s_mem()));
    std::unique_ptr<BIO, BioFree> keyBio(BIO_new(BIO_s_mem()));
    if (!certBio || !keyBio || PEM_write_bio_X509(certBio.get(), cert.get()) != 1 ||
        PEM_write_bio_PrivateKey(keyBio.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1) {
        return fail("PEM encoding");
    }
    // Key first: a cert without its key is detected as invalid on next load.
    return writeFileWithMode(privateKeyPath(), bioToString(keyBio.get()), 0600, errorOut) &&
           writeFileWithMode(certificatePath(), bioToString(certBio.get()), 0644, errorOut);
}

#else  // !TITANS_HAVE_OPENSSL

std::optional<DeveloperRootCertificate> DeveloperRootCertificateManager::loadExisting() const {
    return std::nullopt;
}

bool DeveloperRootCertificateManager::generate(std::string* errorOut) const {
    if (errorOut) *errorOut = "Built without OpenSSL: cannot generate a Cast developer certificate";
    return false;
}

#endif

std::optional<DeveloperRootCertificate> DeveloperRootCertificateManager::ensure(std::string* errorOut) {
    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    if (ec) {
        if (errorOut) *errorOut = "Unable to create certificate directory " + directory_ + ": " + ec.message();
        return std::nullopt;
    }
    ::chmod(directory_.c_str(), 0700);

    const auto now = std::chrono::system_clock::now();
    if (auto existing = loadExisting(); existing && existing->notAfter - now > renewBefore_) {
        ::chmod(privateKeyPath().c_str(), 0600);
        return existing;
    }
    if (!generate(errorOut)) return std::nullopt;
    auto created = loadExisting();
    if (!created) {
        if (errorOut) *errorOut = "Generated developer certificate could not be read back";
        return std::nullopt;
    }
    created->regenerated = true;
    return created;
}

} // namespace titans::cast
