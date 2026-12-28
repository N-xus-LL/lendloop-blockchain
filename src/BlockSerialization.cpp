#include <bit>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include "BlockSerialization.hpp"

namespace {

void appendU64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (std::size_t byteIndex = 0; byteIndex < sizeof(value); ++byteIndex) {
        const std::size_t shift = (sizeof(value) - 1 - byteIndex) * 8;
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

std::uint64_t readU64(const std::vector<std::uint8_t>& bytes, std::size_t& offset) {
    if (bytes.size() - offset < 8)
        throw std::invalid_argument("Malformed packed block: truncated integer");

    std::uint64_t value = 0;
    for (std::size_t byteIndex = 0; byteIndex < sizeof(value); ++byteIndex)
        value = (value << 8) | bytes[offset++];
    return value;
}

void appendString(std::vector<std::uint8_t>& out, const std::string& value) {
    if (std::cmp_greater(value.size(), std::numeric_limits<std::uint64_t>::max()))
        throw std::length_error("Block string is too large to serialize");
    appendU64(out, static_cast<std::uint64_t>(value.size()));
    out.insert(out.end(), value.begin(), value.end());
}

std::string readString(const std::vector<std::uint8_t>& bytes, std::size_t& offset) {
    const std::uint64_t length = readU64(bytes, offset);
    if (std::cmp_greater(length, bytes.size() - offset))
        throw std::invalid_argument("Malformed packed block: truncated string");
    if (std::cmp_greater(length, std::numeric_limits<std::size_t>::max()))
        throw std::invalid_argument("Malformed packed block: string is too large");

    const auto count = static_cast<std::size_t>(length);
    std::string value(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                      bytes.begin() + static_cast<std::ptrdiff_t>(offset + count));
    offset += count;
    return value;
}

} // namespace

std::vector<std::uint8_t> packBlock(const Block& block) {
    std::vector<std::uint8_t> bytes;
    bytes.reserve(32 + block.data.size() + block.previousHash.size() + block.hash.size());

    appendU64(bytes, block.index);
    appendU64(bytes, block.nonce);
    appendU64(bytes, std::bit_cast<std::uint64_t>(block.timestamp));
    bytes.push_back(block.difficulty);
    appendString(bytes, block.data);
    appendString(bytes, block.previousHash);
    appendString(bytes, block.hash);
    return bytes;
}

Block unpackBlock(const std::vector<std::uint8_t>& bytes) {
    std::size_t offset = 0;
    Block block;
    block.index = readU64(bytes, offset);
    block.nonce = readU64(bytes, offset);
    block.timestamp = std::bit_cast<std::int64_t>(readU64(bytes, offset));

    if (offset >= bytes.size())
        throw std::invalid_argument("Malformed packed block: missing difficulty");
    block.difficulty = bytes[offset++];

    block.data = readString(bytes, offset);
    block.previousHash = readString(bytes, offset);
    block.hash = readString(bytes, offset);

    if (offset != bytes.size())
        throw std::invalid_argument("Malformed packed block: unexpected trailing data");
    return block;
}