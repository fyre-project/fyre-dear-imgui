#include "fyre/imgui/sha256.hpp"

#include "fyre/bridge/url_sanitizer.hpp"

namespace fyre::imgui {

namespace {

[[nodiscard]] uint8_t hexNibble(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return static_cast<uint8_t>(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return static_cast<uint8_t>(10 + (c - 'a'));
    }
    if (c >= 'A' && c <= 'F') {
        return static_cast<uint8_t>(10 + (c - 'A'));
    }
    return 0;
}

} // namespace

std::string sha256Hex(std::string_view input) {
    return bridge::sha256Hex(input);
}

std::array<uint8_t, 32> sha256Bytes(std::string_view input) {
    const std::string hex = bridge::sha256Hex(input);
    std::array<uint8_t, 32> digest{};
    if (hex.size() >= 64u) {
        for (size_t i = 0; i < 32u; ++i) {
            digest[i] = static_cast<uint8_t>((hexNibble(hex[i * 2u]) << 4u) | hexNibble(hex[i * 2u + 1u]));
        }
    }
    return digest;
}

} // namespace fyre::imgui
