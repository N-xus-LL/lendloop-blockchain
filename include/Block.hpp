#pragma once

#include <string>
#include <cstdint>

class Block {
public:
    std::uint64_t index         = 0;
    std::uint64_t nonce         = 0;
    std::int64_t timestamp      = 0;
    std::string data;
    std::string previousHash;
    std::string hash;
    std::uint8_t difficulty     = 0;

    Block() = default;
    Block(
        std::uint64_t index, std::int64_t timestamp, std::string data,
        std::string previousHash, std::uint8_t difficulty
    );

    [[nodiscard]] std::string calculateHash() const;
    [[nodiscard]] std::string calculateHashForNonce(std::uint64_t value) const;
    [[nodiscard]] bool hasValidDifficulty() const;
    [[nodiscard]] bool meetsDifficulty(const std::string& digest) const;
};
