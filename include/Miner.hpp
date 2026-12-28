#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include "Block.hpp"

using MpiRank = std::uint32_t;
using MpiWorldSize = std::uint32_t;

struct NonceRange {
    std::uint64_t start  = 0;
    std::uint64_t stride = 1;
    std::uint64_t limit  = std::numeric_limits<std::uint64_t>::max();
};

struct MiningResult {
    std::uint64_t nonce = std::numeric_limits<std::uint64_t>::max(); // sentinel
    Block block;
    bool found = false;

    explicit operator bool() const noexcept { return found; }
};

class Miner {
public:
    virtual ~Miner() = default;
    [[nodiscard]] virtual MiningResult tryMine(const Block& candidate) const = 0;

    [[nodiscard]] Block mine(const Block& candidate) const {
        MiningResult mr = tryMine(candidate);
        if (!mr) throw std::overflow_error("No valid nonce found");
        return mr.block;
    }

protected:
    explicit Miner(const NonceRange &range = {}) : nonceRange_(range) {
        if (nonceRange_.stride == 0) throw std::invalid_argument("NonceRange stride must be positive");
    }
    [[nodiscard]] const NonceRange& range() const noexcept { return nonceRange_; }

private:
    NonceRange nonceRange_;
};

class SequentialMiner final : public Miner {
public:
    explicit SequentialMiner(const NonceRange &range = {}) : Miner(range) {}
    [[nodiscard]] MiningResult tryMine(const Block& candidate) const override;
};

class ThreadedMiner final : public Miner {
public:
    ThreadedMiner(std::size_t workerCount, const NonceRange &range = {})
    : Miner(range), workerCount_(workerCount) {
        if (workerCount == 0) throw std::invalid_argument("Number of workers must be positive");
    }
    [[nodiscard]] MiningResult tryMine(const Block& candidate) const override;

private:
    std::size_t workerCount_;
};

class MPIMiner final : public Miner {
public:
    MPIMiner(std::size_t workerCount, MpiRank rank, MpiWorldSize worldSize, const NonceRange &range = {})
    : Miner(range), workerCount_(workerCount), rank_(rank), worldSize_(worldSize) {
        if (workerCount == 0) throw std::invalid_argument("Number of workers must be positive");
        if (worldSize == 0 || rank >= worldSize)
            throw std::invalid_argument("Invalid MPI rank or world size");
    }
    [[nodiscard]] MiningResult tryMine(const Block& candidate) const override;
private:
    std::size_t workerCount_;
    MpiRank rank_;
    MpiWorldSize worldSize_;
};
