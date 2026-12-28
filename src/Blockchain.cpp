#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include "Blockchain.hpp"

static std::uint8_t difficultyForNextBlock(
    const std::vector<Block>& chain, std::size_t existingBlockCount, std::uint8_t initialDifficulty
) {
    if (existingBlockCount == 1) return initialDifficulty;

    const std::size_t minedBlockCount = existingBlockCount - 1;
    if (minedBlockCount % Blockchain::difficultyAdjustmentInterval != 0)
        return chain[existingBlockCount - 1].difficulty;

    const Block& adjustmentBlock = chain[existingBlockCount - Blockchain::difficultyAdjustmentInterval];
    const Block& lastBlock = chain[existingBlockCount - 1];
    constexpr std::int64_t expectedTime = Blockchain::blockGenerationIntervalSeconds
        * static_cast<std::int64_t>(Blockchain::difficultyAdjustmentInterval);
    const long double actualTime = static_cast<long double>(lastBlock.timestamp)
        - static_cast<long double>(adjustmentBlock.timestamp);

    std::int16_t difficulty = adjustmentBlock.difficulty;
    if      (actualTime < static_cast<long double>(expectedTime) / 2) ++difficulty;
    else if (actualTime > static_cast<long double>(expectedTime) * 2) --difficulty;

    return static_cast<std::uint8_t>(std::clamp<std::int16_t>(difficulty, 0, 64));
}

Blockchain::Blockchain(std::uint8_t initialDifficulty) : initialDifficulty(initialDifficulty) {
    if (initialDifficulty > 64)
        throw std::invalid_argument("Difficulty must be between 0 and 64");

    Block genesis(0, 0, "LendLoop", "0", 0);
    genesis.hash = genesis.calculateHash();
    chainBlocks.push_back(genesis);
}

Block Blockchain::createCandidate(const std::string& data, std::int64_t timestamp) const {
    if (tip().index == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Block index exhausted");

    return {tip().index + 1, timestamp, data, tip().hash, difficultyForNextBlock()};
}

bool Blockchain::appendBlock(const Block& block) {
    if (block.difficulty != difficultyForNextBlock() || !validateBlock(block, tip()) )
        return false;

    chainBlocks.push_back(block);
    return true;
}

std::uint8_t Blockchain::difficultyForNextBlock() const {
    return ::difficultyForNextBlock(chainBlocks, chainBlocks.size(), initialDifficulty);
}

bool Blockchain::validateBlock(const Block& current, const Block& previous) {
    return previous.index < std::numeric_limits<std::uint64_t>::max()
        && current.index == previous.index + 1
        && current.previousHash == previous.hash
        && current.meetsDifficulty(current.hash)
        && current.hash == current.calculateHash();
}

bool Blockchain::validateChain(const std::vector<Block>& chain) {
    if (chain.empty()) return false;

    const Block& genesis = chain.front();
    if (genesis.index != 0 || genesis.previousHash != "0" || genesis.difficulty != 0
        || genesis.data != "LendLoop" || genesis.timestamp != 0 || genesis.nonce != 0
        || !genesis.meetsDifficulty(genesis.hash) || genesis.hash != genesis.calculateHash()) {
        return false;
    }

    const std::uint8_t initialDifficulty = chain.size() > 1 ? chain[1].difficulty : 0;
    for (std::size_t i = 1; i < chain.size(); ++i) {
        if (chain[i].difficulty != ::difficultyForNextBlock(chain, i, initialDifficulty)
            || !validateBlock(chain[i], chain[i - 1])) {
            return false;
        }
    }

    return true;
}
