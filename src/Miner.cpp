#include <atomic>
#include <chrono>
#include <climits>
#include <exception>
#include <future>
#include <limits>
#include <mpi.h>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>
#include "Miner.hpp"
#include "BlockSerialization.hpp"

namespace {

std::uint64_t checkedMultiply(std::uint64_t a, std::uint64_t b, const char* message) {
    if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a)
        throw std::overflow_error(message);
    return a * b;
}

std::uint64_t checkedAdd(std::uint64_t a, std::uint64_t b, const char* message) {
    if (b > std::numeric_limits<std::uint64_t>::max() - a)
        throw std::overflow_error(message);
    return a + b;
}

void checkMpi(int errorCode, const char* operation) {
    if (errorCode == MPI_SUCCESS) return;

    char errorText[MPI_MAX_ERROR_STRING]{};
    int textLength = 0;
    MPI_Error_string(errorCode, errorText, &textLength);
    throw std::runtime_error(std::string(operation) + " failed: " + std::string(errorText, static_cast<std::size_t>(textLength)));
}

int mpiRankToInt(const MpiRank rank) {
    if (rank > static_cast<MpiRank>(INT_MAX))
        throw std::overflow_error("MPI rank exceeds the supported communicator range");
    return static_cast<int>(rank);
}

Block broadcastBlock(const Block& rootBlock, MpiRank root, MpiRank rank) {
    const int mpiRoot = mpiRankToInt(root);
    std::vector<std::uint8_t> bytes;
    if (rank == root)
        bytes = packBlock(rootBlock);

    if (std::cmp_greater(bytes.size(), std::numeric_limits<std::uint64_t>::max()))
        throw std::length_error("Packed block is too large to report its serialized size");
    std::uint64_t byteCount = bytes.size();
    checkMpi(MPI_Bcast(&byteCount, 1, MPI_UINT64_T, mpiRoot, MPI_COMM_WORLD), "MPI_Bcast(block size)");

    if (byteCount > static_cast<std::uint64_t>(INT_MAX))
        throw std::length_error("Packed block is too large for a single MPI_Bcast");
    if (std::cmp_greater(byteCount, std::numeric_limits<std::size_t>::max()))
        throw std::length_error("Packed block is too large for this process to store");

    if (rank != root)
        bytes.resize(static_cast<std::size_t>(byteCount));

    checkMpi(MPI_Bcast(bytes.data(), static_cast<int>(byteCount), MPI_BYTE, mpiRoot, MPI_COMM_WORLD), "MPI_Bcast(block data)");

    return unpackBlock(bytes);
}

MiningResult mineWithThreads(
    const Block& candidate,
    std::size_t workerCount,
    const NonceRange& nonceRange,
    const std::atomic<bool>* externalStop = nullptr) {

    if (!candidate.hasValidDifficulty())
        throw std::invalid_argument("Difficulty must be between 0 and 64");
    if (workerCount == 0)
        throw std::invalid_argument("Number of workers must be positive");
    if (nonceRange.stride == 0)
        throw std::invalid_argument("NonceRange stride must be positive");


    std::atomic<bool> localStop{false};
    std::exception_ptr error;
    MiningResult result;
    std::mutex resultMutex;

    const auto shouldStop = [&]() {
        return localStop.load(std::memory_order_relaxed) ||
            (externalStop != nullptr && externalStop->load(std::memory_order_relaxed));
    };

    auto search = [&](std::uint64_t nonce) {
        try {
            while (!shouldStop()) {
                if (nonce > nonceRange.limit) return;

                auto hash = candidate.calculateHashForNonce(nonce);
                if (candidate.meetsDifficulty(hash)) {
                    if (!localStop.exchange(true, std::memory_order_acq_rel)) {
                        std::lock_guard lock(resultMutex);
                        result.found = true;
                        result.nonce = nonce;
                        result.block = candidate;
                        result.block.nonce = nonce;
                        result.block.hash  = std::move(hash);
                    }
                    return;
                }

                const std::uint64_t remaining = nonceRange.limit - nonce;
                if (std::cmp_greater(workerCount, remaining / nonceRange.stride)) return;

                const std::uint64_t step = static_cast<std::uint64_t>(workerCount) * nonceRange.stride;
                nonce += step;
            }
        } catch (...) {
            if (!localStop.exchange(true, std::memory_order_acq_rel)) {
                std::lock_guard lock(resultMutex);
                error = std::current_exception();
            }
        }
    };

    std::vector<std::thread> workers;
    workers.reserve(workerCount);

    try {
        for (std::size_t i = 0; i < workerCount && !shouldStop(); ++i) {
            const auto workerIndex = static_cast<std::uint64_t>(i);
            if (workerIndex > (std::numeric_limits<std::uint64_t>::max() - nonceRange.start) / nonceRange.stride) {
                break;
            }
            const std::uint64_t firstNonce = nonceRange.start + workerIndex * nonceRange.stride;
            if (firstNonce > nonceRange.limit) break;
            workers.emplace_back(search, firstNonce);
        }
    } catch (...) {
        localStop.store(true, std::memory_order_relaxed);
        for (auto& w : workers) if (w.joinable()) w.join();
        throw;
    }

    for (auto& w : workers) w.join();

    if (error) std::rethrow_exception(error);
    return result;
}

} // namespace

MiningResult SequentialMiner::tryMine(const Block& candidate) const {
    if (!candidate.hasValidDifficulty())
        throw std::invalid_argument("Difficulty must be between 0 and 64");

    const NonceRange& r = range();
    Block result = candidate;

    for (std::uint64_t nonce = r.start; ; ) {
        if (nonce > r.limit) return {};     // exhausted, not an error

        result.nonce = nonce;
        result.hash  = candidate.calculateHashForNonce(nonce);

        if (candidate.meetsDifficulty(result.hash)) {
            MiningResult out;
            out.found = true;
            out.nonce = nonce;
            out.block = std::move(result);
            return out;
        }

        if (r.stride > r.limit - nonce) return {};  // next step would exceed the range
        nonce += r.stride;
    }
}

MiningResult ThreadedMiner::tryMine(const Block& candidate) const {
    return mineWithThreads(candidate, workerCount_, range());
}

MiningResult MPIMiner::tryMine(const Block& candidate) const {
    int initialized = 0;
    int finalized = 0;
    checkMpi(MPI_Initialized(&initialized), "MPI_Initialized");
    checkMpi(MPI_Finalized(&finalized), "MPI_Finalized");
    if (!initialized || finalized)
        throw std::logic_error("MPI is not initialized or is finalized");

    int mpiRank = -1;
    int mpiWorldSize = 0;
    checkMpi(MPI_Comm_rank(MPI_COMM_WORLD, &mpiRank), "MPI_Comm_rank");
    checkMpi(MPI_Comm_size(MPI_COMM_WORLD, &mpiWorldSize), "MPI_Comm_size");
    if (mpiRank < 0 || mpiWorldSize <= 0
        || static_cast<std::uint64_t>(mpiWorldSize) > std::numeric_limits<MpiWorldSize>::max())
        throw std::runtime_error("MPI returned an invalid rank or world size");
    if (static_cast<MpiRank>(mpiRank) != rank_ || static_cast<MpiWorldSize>(mpiWorldSize) != worldSize_)
        throw std::logic_error("rank or world size does not match MPI_COMM_WORLD");

    const Block sharedCandidate = broadcastBlock(candidate, 0, rank_);
    if (!sharedCandidate.hasValidDifficulty())
        throw std::invalid_argument("Difficulty must be between 0 and 64");

    const auto& baseRange = range();
    const std::uint64_t rankOffset = checkedMultiply(
        static_cast<std::uint64_t>(rank_), baseRange.stride, "MPI nonce start overflow");
    const std::uint64_t localStride = checkedMultiply(
        static_cast<std::uint64_t>(worldSize_), baseRange.stride, "MPI nonce stride overflow");
    const NonceRange localRange {
        checkedAdd(baseRange.start, rankOffset, "MPI nonce start overflow"),
        localStride,
        baseRange.limit
    };

    std::atomic stopLocalMining{false};
    auto miningFuture = std::async(std::launch::async, [&]() {
        return mineWithThreads(sharedCandidate, workerCount_, localRange, &stopLocalMining);
    });

    MiningResult localResult;
    bool localMiningFinished = false;

    try {
        while (true) {
            if (!localMiningFinished) {
                if (miningFuture.wait_for(std::chrono::milliseconds(2)) == std::future_status::ready) {
                    localResult = miningFuture.get();
                    localMiningFinished = true;
                }
            }
            else {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }

            std::uint32_t localState[2] = {
                (localMiningFinished && localResult.found) ? 1U : 0U,
                localMiningFinished ? 1U : 0U
            };
            std::uint32_t globalState[2] = {0, 0};
            checkMpi(MPI_Allreduce(localState, globalState, 2, MPI_UINT32_T, MPI_SUM, MPI_COMM_WORLD), "MPI_Allreduce(mining status)");

            if (globalState[0] > 0) break;
            if (globalState[1] == worldSize_)
                throw std::overflow_error("All MPI processes exhausted the nonce range, no solution found");
        }
    }
    catch (...) {
        stopLocalMining.store(true, std::memory_order_relaxed);
        if (miningFuture.valid()) miningFuture.wait();
        throw;
    }

    stopLocalMining.store(true, std::memory_order_relaxed);
    if (!localMiningFinished) {
        localResult = miningFuture.get();
        localMiningFinished = true;
    }

    std::uint32_t candidateWinner = localResult.found ? rank_ : std::numeric_limits<std::uint32_t>::max();
    std::uint32_t winnerRank = std::numeric_limits<std::uint32_t>::max();
    checkMpi(MPI_Allreduce(&candidateWinner, &winnerRank, 1, MPI_UINT32_T, MPI_MIN, MPI_COMM_WORLD), "MPI_Allreduce(winning rank)");

    if (winnerRank >= worldSize_)
        throw std::runtime_error("MPI could not identify the process that found the block");

    const Block winnerBlock = broadcastBlock(localResult.found ? localResult.block : Block{}, winnerRank, rank_);

    const bool sameCandidate = winnerBlock.index == sharedCandidate.index
        && winnerBlock.timestamp == sharedCandidate.timestamp
        && winnerBlock.data == sharedCandidate.data
        && winnerBlock.previousHash == sharedCandidate.previousHash
        && winnerBlock.difficulty == sharedCandidate.difficulty;
    if (!sameCandidate || winnerBlock.hash != winnerBlock.calculateHash()
        || !winnerBlock.meetsDifficulty(winnerBlock.hash)) {
        throw std::runtime_error("Received MPI mining result failed block validation");
    }

    MiningResult result;
    result.found = true;
    result.nonce = winnerBlock.nonce;
    result.block = winnerBlock;
    return result;
}