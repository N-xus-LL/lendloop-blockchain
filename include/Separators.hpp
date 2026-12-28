#pragma once

#include <cstdint>
#include <string>

namespace separators {

inline constexpr std::uint8_t separator_length = 160;
inline const std::string separator_major(separator_length, '=');
inline const std::string separator_minor(separator_length, '-');

}