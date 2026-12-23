#include "streaming/Aes128CtrDecryptor.hpp"

#include <openssl/evp.h>

namespace titans::streaming {

bool Aes128CtrDecryptor::setKeyIv(const std::array<std::uint8_t, 16>& key,
                                  const std::array<std::uint8_t, 16>& iv) {
    key_ = key;
    iv_ = iv;
    configured_ = true;
    return true;
}

bool Aes128CtrDecryptor::decrypt(const std::uint8_t* input, std::size_t size,
                                 std::vector<std::uint8_t>& output) {
    if (!configured_ || !input || size == 0) return false;
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    output.resize(size);
    int written = 0;
    int finalWritten = 0;
    bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_128_ctr(), nullptr,
                                 key_.data(), iv_.data()) == 1 &&
              EVP_DecryptUpdate(ctx, output.data(), &written, input,
                                static_cast<int>(size)) == 1 &&
              EVP_DecryptFinal_ex(ctx, output.data() + written,
                                  &finalWritten) == 1;
    output.resize(static_cast<std::size_t>(written + finalWritten));
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

} // namespace titans::streaming
