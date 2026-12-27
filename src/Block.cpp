#include "Block.h"

#include <openssl/evp.h>
#include <stdexcept>
#include <utility>

Block::Block(int index, std::string data, std::int64_t timestamp,
             std::string previousHash, int difficulty)
    : index(index), data(std::move(data)), timestamp(timestamp),
      previousHash(std::move(previousHash)), difficulty(difficulty) {}

std::string Block::calculateHash() const {
    return calculateHashForNonce(nonce);
}

std::string Block::calculateHashForNonce(std::uint64_t value) const {
    const std::string input = std::to_string(index) + data + std::to_string(timestamp)
                            + previousHash + std::to_string(difficulty) + std::to_string(value);

    unsigned char digest[32];
    if (EVP_Digest(input.data(), input.size(), digest, nullptr, EVP_sha256(), nullptr) != 1) {
        throw std::runtime_error("SHA-256 calculation failed");
    }

    constexpr char hex[] = "0123456789abcdef";
    std::string result(64, '0');
    for (int i = 0; i < 32; ++i) {
        result[2 * i] = hex[digest[i] >> 4];
        result[2 * i + 1] = hex[digest[i] & 15];
    }
    return result;
}

bool Block::validDifficulty() const {
    return difficulty >= 0 && difficulty <= 64;
}

bool Block::meetsDifficulty(const std::string& digest) const {
    if (!validDifficulty() || digest.size() != 64) {
        return false;
    }
    for (int i = 0; i < difficulty; ++i) {
        if (digest[i] != '0') {
            return false;
        }
    }
    return true;
}
