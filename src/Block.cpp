#include <cstddef>
#include <openssl/evp.h>
#include <stdexcept>
#include <utility>

#include "Block.hpp"


Block::Block(
    std::uint64_t index, std::int64_t timestamp, std::string data,
    std::string previousHash, std::uint8_t difficulty
) : index(index), timestamp(timestamp), data(std::move(data)),
    previousHash(std::move(previousHash)), difficulty(difficulty) {}

std::string Block::calculateHash() const { return calculateHashForNonce(nonce); }

std::string Block::calculateHashForNonce(std::uint64_t value) const {
    const std::string input =
        std::to_string(index) + data + std::to_string(timestamp)
        + previousHash + std::to_string(difficulty) + std::to_string(value);

    unsigned char digest[32];
    if (EVP_Digest(input.data(), input.size(), digest, nullptr, EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("SHA-256 calculation failed");

    std::string result(64, '0');
    for (std::uint8_t i = 0; i < 32; ++i) {
        constexpr char hex[] = "0123456789abcdef";
        result[2 * i] = hex[digest[i] >> 4];
        result[2 * i + 1] = hex[digest[i] & 15];
    }

    return result;
}

bool Block::hasValidDifficulty() const { return difficulty <= 64; }

bool Block::meetsDifficulty(const std::string& digest) const {
    if (!hasValidDifficulty() || digest.size() != 64)
        return false;

    for (std::size_t i = 0; i < difficulty; ++i)
        if (digest[i] != '0') return false;

    return true;
}
