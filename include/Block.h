#pragma once

#include <cstdint>
#include <string>

class Block {
public:
    int index;
    std::string data;
    std::int64_t timestamp;
    std::string previousHash;
    int difficulty;
    std::uint64_t nonce = 0;
    std::string hash;

    Block(int index, std::string data, std::int64_t timestamp,
          std::string previousHash, int difficulty);

    std::string calculateHash() const;
    std::string calculateHashForNonce(std::uint64_t value) const;
    bool validDifficulty() const;
    bool meetsDifficulty(const std::string& digest) const;
};
