#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace titans::streaming {

class Aes128CtrDecryptor {
public:
    bool setKeyIv(const std::array<std::uint8_t, 16>& key,
                  const std::array<std::uint8_t, 16>& iv);
    bool decrypt(const std::uint8_t* input, std::size_t size,
                 std::vector<std::uint8_t>& output);

private:
    std::array<std::uint8_t, 16> key_{};
    std::array<std::uint8_t, 16> iv_{};
    bool configured_ = false;
};

} // namespace titans::streaming
