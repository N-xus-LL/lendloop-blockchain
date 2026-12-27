#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "Block.hpp"

class Blockchain {
public:
    static constexpr std::int64_t blockGenerationIntervalSeconds = 10;
    static constexpr std::size_t difficultyAdjustmentInterval = 10;

    explicit Blockchain(std::uint8_t initialDifficulty = 0);
    [[nodiscard]] const Block& tip() const { return chainBlocks.back(); }
    [[nodiscard]] const std::vector<Block>& blocks() const { return chainBlocks; }

    [[nodiscard]] Block createCandidate(const std::string& data, std::int64_t timestamp) const;
    bool appendBlock(const Block& block);
    static bool validateBlock(const Block& current, const Block& previous);
    static bool validateChain(const std::vector<Block>& chain);
    [[nodiscard]] bool validateChain() const { return validateChain(chainBlocks); }

private:
    std::vector<Block> chainBlocks;
    std::uint8_t initialDifficulty;

    [[nodiscard]] std::uint8_t difficultyForNextBlock() const;
};
