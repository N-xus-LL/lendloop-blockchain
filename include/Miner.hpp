#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mpi.h>
#include <stdexcept>
#include "Block.hpp"

class SharedStopSignal;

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
    [[nodiscard]] virtual std::unique_ptr<class PreparedMining> prepareMining(const Block& candidate) const = 0;

    [[nodiscard]] MiningResult tryMine(const Block& candidate) const;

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

class PreparedMining {
public:
    virtual ~PreparedMining() = default;
    virtual void start() = 0;
    [[nodiscard]] virtual MiningResult joinWorkers() = 0;
    virtual void synchronize() {}
    [[nodiscard]] virtual MiningResult selectProof(MiningResult localResult) {
        return localResult;
    }
};

class SequentialMiner final : public Miner {
public:
    explicit SequentialMiner(const NonceRange &range = {}) : Miner(range) {}
    [[nodiscard]] std::unique_ptr<PreparedMining> prepareMining(const Block& candidate) const override;
};

class ThreadedMiner final : public Miner {
public:
    ThreadedMiner(std::size_t workerCount, const NonceRange &range = {})
    : Miner(range), workerCount_(workerCount) {
        if (workerCount == 0) throw std::invalid_argument("Number of workers must be positive");
    }
    [[nodiscard]] std::unique_ptr<PreparedMining> prepareMining(const Block& candidate) const override;

private:
    std::size_t workerCount_;
};

class MPIMiner final : public Miner {
public:
    MPIMiner(std::size_t workerCount, MPI_Comm communicator, MPI_Comm completionCommunicator,
             MpiRank rank, MpiWorldSize groupSize,
             const NonceRange &range = {}, SharedStopSignal* sharedStopSignal = nullptr)
    : Miner(range), workerCount_(workerCount), communicator_(communicator),
      completionCommunicator_(completionCommunicator), rank_(rank), groupSize_(groupSize),
      sharedStopSignal_(sharedStopSignal) {
        if (workerCount == 0) throw std::invalid_argument("Number of workers must be positive");
        if (communicator == MPI_COMM_NULL) throw std::invalid_argument("MPI communicator must not be null");
        if (completionCommunicator == MPI_COMM_NULL)
            throw std::invalid_argument("MPI completion communicator must not be null");
        if (groupSize == 0 || rank >= groupSize)
            throw std::invalid_argument("Invalid MPI subgroup rank or size");
    }
    [[nodiscard]] std::unique_ptr<PreparedMining> prepareMining(const Block& candidate) const override;

private:
    std::size_t workerCount_;
    MPI_Comm communicator_;
    MPI_Comm completionCommunicator_;
    MpiRank rank_;
    MpiWorldSize groupSize_;
    SharedStopSignal* sharedStopSignal_;
};
