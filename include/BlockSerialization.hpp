#pragma once

#include <cstdint>
#include <vector>

#include "Block.hpp"

[[nodiscard]] std::vector<std::uint8_t> packBlock(const Block& block);
[[nodiscard]] Block unpackBlock(const std::vector<std::uint8_t>& bytes);