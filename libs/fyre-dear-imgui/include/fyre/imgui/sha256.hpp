#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace fyre::imgui {

[[nodiscard]] std::array<uint8_t, 32> sha256Bytes(std::string_view input);
[[nodiscard]] std::string sha256Hex(std::string_view input);

} // namespace fyre::imgui
