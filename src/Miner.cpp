#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <exception>
#include <limits>
#include <mpi.h>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>
#include "Miner.hpp"
#include "BlockSerialization.hpp"
#include "SharedStopSignal.hpp"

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

Block broadcastBlock(const Block& rootBlock, MpiRank root, MpiRank rank, MPI_Comm communicator) {
    const int mpiRoot = mpiRankToInt(root);
    std::vector<std::uint8_t> bytes;
    if (rank == root)
        bytes = packBlock(rootBlock);

    if (std::cmp_greater(bytes.size(), std::numeric_limits<std::uint64_t>::max()))
        throw std::length_error("Packed block is too large to report its serialized size");
    std::uint64_t byteCount = bytes.size();
    checkMpi(MPI_Bcast(&byteCount, 1, MPI_UINT64_T, mpiRoot, communicator), "MPI_Bcast(block size)");

    if (byteCount > static_cast<std::uint64_t>(INT_MAX))
        throw std::length_error("Packed block is too large for a single MPI_Bcast");
    if (std::cmp_greater(byteCount, std::numeric_limits<std::size_t>::max()))
        throw std::length_error("Packed block is too large for this process to store");

    if (rank != root)
        bytes.resize(static_cast<std::size_t>(byteCount));

    checkMpi(MPI_Bcast(bytes.data(), static_cast<int>(byteCount), MPI_BYTE, mpiRoot, communicator), "MPI_Bcast(block data)");

    return unpackBlock(bytes);
}

class WorkerPoolMining final : public PreparedMining {
public:
    WorkerPoolMining(const Block& candidate, const std::size_t workerCount, const NonceRange& nonceRange,
                     SharedStopSignal* sharedStopSignal = nullptr, const MpiRank mpiRank = 0)
        : candidate_(candidate), workerCount_(workerCount), nonceRange_(nonceRange),
          sharedStopSignal_(sharedStopSignal), mpiRank_(mpiRank) {
        if (!candidate_.hasValidDifficulty())
            throw std::invalid_argument("Difficulty must be between 0 and 64");
        if (workerCount_ == 0) throw std::invalid_argument("Number of workers must be positive");
        if (nonceRange_.stride == 0) throw std::invalid_argument("NonceRange stride must be positive");

        workers_.reserve(workerCount_);
        try {
            for (std::size_t index = 0; index < workerCount_; ++index)
                workers_.emplace_back([this, index] { search(index); });
        } catch (...) {
            {
                std::lock_guard lock(gateMutex_);
                cancelled_ = true;
                released_ = true;
            }
            gate_.notify_all();
            for (std::thread& worker : workers_)
                if (worker.joinable()) worker.join();
            throw;
        }
    }

    ~WorkerPoolMining() override {
        if (joined_) return;
        {
            std::lock_guard lock(gateMutex_);
            cancelled_ = true;
            released_ = true;
        }
        gate_.notify_all();
        for (std::thread& worker : workers_)
            if (worker.joinable()) worker.join();
    }

    void start() override {
        {
            std::lock_guard lock(gateMutex_);
            if (started_) throw std::logic_error("Mining worker pool has already been started");
            started_ = true;
            released_ = true;
        }
        gate_.notify_all();
    }

    MiningResult joinWorkers() override {
        if (!started_) throw std::logic_error("Mining worker pool must be started before joining");
        if (joined_) throw std::logic_error("Mining worker pool has already been joined");
        for (std::thread& worker : workers_)
            if (worker.joinable()) worker.join();
        joined_ = true;
        if (error_) std::rethrow_exception(error_);
        return result_;
    }

private:
    void search(const std::size_t workerIndex) {
        {
            std::unique_lock lock(gateMutex_);
            gate_.wait(lock, [this] { return released_; });
            if (cancelled_) return;
        }

        const std::uint64_t index = static_cast<std::uint64_t>(workerIndex);
        if (index > (std::numeric_limits<std::uint64_t>::max() - nonceRange_.start) / nonceRange_.stride)
            return;
        std::uint64_t nonce = nonceRange_.start + index * nonceRange_.stride;

        try {
            while (!stop_.load(std::memory_order_relaxed)
                   && (!sharedStopSignal_ || !sharedStopSignal_->isStopped())) {
                if (nonce > nonceRange_.limit) return;
                std::string hash = candidate_.calculateHashForNonce(nonce);
                if (candidate_.meetsDifficulty(hash)) {
                    if (!stop_.exchange(true, std::memory_order_acq_rel)) {
                        if (sharedStopSignal_) (void)sharedStopSignal_->announceProof(mpiRank_);
                        std::lock_guard lock(resultMutex_);
                        result_.found = true;
                        result_.nonce = nonce;
                        result_.block = candidate_;
                        result_.block.nonce = nonce;
                        result_.block.hash = std::move(hash);
                    }
                    return;
                }

                const std::uint64_t remaining = nonceRange_.limit - nonce;
                if (std::cmp_greater(workerCount_, remaining / nonceRange_.stride)) return;
                nonce += static_cast<std::uint64_t>(workerCount_) * nonceRange_.stride;
            }
        } catch (...) {
            if (!stop_.exchange(true, std::memory_order_acq_rel)) {
                if (sharedStopSignal_) sharedStopSignal_->requestStop();
                std::lock_guard lock(resultMutex_);
                error_ = std::current_exception();
            }
        }
    }

    Block candidate_;
    std::size_t workerCount_;
    NonceRange nonceRange_;
    SharedStopSignal* sharedStopSignal_;
    MpiRank mpiRank_;
    std::atomic<bool> stop_{false};
    std::mutex gateMutex_;
    std::condition_variable gate_;
    bool released_ = false;
    bool cancelled_ = false;
    bool started_ = false;
    bool joined_ = false;
    MiningResult result_;
    std::exception_ptr error_;
    std::mutex resultMutex_;
    std::vector<std::thread> workers_;
};

class SequentialMining final : public PreparedMining {
public:
    SequentialMining(const Block& candidate, const NonceRange& range)
        : candidate_(candidate), range_(range) {}

    void start() override {
        if (started_) throw std::logic_error("Sequential mining has already been started");
        started_ = true;
        if (!candidate_.hasValidDifficulty())
            throw std::invalid_argument("Difficulty must be between 0 and 64");
        Block resultBlock = candidate_;
        for (std::uint64_t nonce = range_.start; ; ) {
            if (nonce > range_.limit) return;
            resultBlock.nonce = nonce;
            resultBlock.hash = candidate_.calculateHashForNonce(nonce);
            if (candidate_.meetsDifficulty(resultBlock.hash)) {
                result_.found = true;
                result_.nonce = nonce;
                result_.block = std::move(resultBlock);
                return;
            }
            if (range_.stride > range_.limit - nonce) return;
            nonce += range_.stride;
        }
    }

    MiningResult joinWorkers() override {
        if (!started_) throw std::logic_error("Sequential mining must be started before joining");
        return result_;
    }

private:
    Block candidate_;
    NonceRange range_;
    MiningResult result_;
    bool started_ = false;
};

class MpiMining final : public PreparedMining {
public:
    MpiMining(std::unique_ptr<PreparedMining> workers, MPI_Comm communicator,
              MPI_Comm completionCommunicator, const MpiRank rank, const MpiWorldSize groupSize,
              const Block& sharedCandidate, SharedStopSignal* sharedStopSignal)
        : workers_(std::move(workers)), communicator_(communicator),
          completionCommunicator_(completionCommunicator), rank_(rank), groupSize_(groupSize),
          sharedCandidate_(sharedCandidate), sharedStopSignal_(sharedStopSignal) {}

    void start() override { workers_->start(); }

    MiningResult joinWorkers() override {
        try {
            return workers_->joinWorkers();
        } catch (...) {
            localError_ = std::current_exception();
            return {};
        }
    }

    void synchronize() override {
        if (groupSize_ == 1) return;
        checkMpi(MPI_Barrier(completionCommunicator_), "MPI_Barrier(mining completion)");
    }

    MiningResult selectProof(MiningResult localResult) override {
        if (groupSize_ == 1) {
            if (localError_) throw std::runtime_error("A local MPI mining worker failed");
            if (!localResult.found)
                throw std::overflow_error("All MPI ranks exhausted the nonce range, no solution found");

            const Block& winnerBlock = localResult.block;
            const bool sameCandidate = winnerBlock.index == sharedCandidate_.index
                && winnerBlock.timestamp == sharedCandidate_.timestamp
                && winnerBlock.data == sharedCandidate_.data
                && winnerBlock.previousHash == sharedCandidate_.previousHash
                && winnerBlock.difficulty == sharedCandidate_.difficulty;
            if (!sameCandidate || localResult.nonce != winnerBlock.nonce
                || winnerBlock.hash != winnerBlock.calculateHash()
                || !winnerBlock.meetsDifficulty(winnerBlock.hash))
                throw std::runtime_error("Received MPI mining result failed block validation");
            return localResult;
        }

        int localFailure = localError_ ? 1 : 0;
        int anyFailure = 0;
        checkMpi(MPI_Allreduce(&localFailure, &anyFailure, 1, MPI_INT, MPI_MAX, communicator_),
                 "MPI_Allreduce(worker errors)");
        if (anyFailure) throw std::runtime_error("A local MPI mining worker failed");
        std::uint32_t winnerRank = std::numeric_limits<std::uint32_t>::max();
        if (sharedStopSignal_) {
            winnerRank = sharedStopSignal_->winningRank();
            int invalidWinnerProof = winnerRank == rank_ && !localResult.found ? 1 : 0;
            int anyInvalidWinnerProof = 0;
            checkMpi(MPI_Allreduce(&invalidWinnerProof, &anyInvalidWinnerProof, 1, MPI_INT, MPI_MAX,
                                   communicator_),
                     "MPI_Allreduce(shared winner proof validation)");
            if (anyInvalidWinnerProof)
                throw std::runtime_error("Shared stop signal selected a rank without a local proof");
        } else {
            const std::uint32_t candidateWinner = localResult.found
                ? rank_ : std::numeric_limits<std::uint32_t>::max();
            checkMpi(MPI_Allreduce(&candidateWinner, &winnerRank, 1, MPI_UINT32_T, MPI_MIN, communicator_),
                     "MPI_Allreduce(winning rank)");
        }
        if (winnerRank >= groupSize_)
            throw std::overflow_error("All MPI ranks exhausted the nonce range, no solution found");

        const Block winnerBlock = broadcastBlock(localResult.found ? localResult.block : Block{},
                                                 winnerRank, rank_, communicator_);
        const bool sameCandidate = winnerBlock.index == sharedCandidate_.index
            && winnerBlock.timestamp == sharedCandidate_.timestamp
            && winnerBlock.data == sharedCandidate_.data
            && winnerBlock.previousHash == sharedCandidate_.previousHash
            && winnerBlock.difficulty == sharedCandidate_.difficulty;
        if (!sameCandidate || winnerBlock.hash != winnerBlock.calculateHash()
            || !winnerBlock.meetsDifficulty(winnerBlock.hash))
            throw std::runtime_error("Received MPI mining result failed block validation");

        MiningResult result;
        result.found = true;
        result.nonce = winnerBlock.nonce;
        result.block = winnerBlock;
        return result;
    }

private:
    std::unique_ptr<PreparedMining> workers_;
    MPI_Comm communicator_;
    MPI_Comm completionCommunicator_;
    MpiRank rank_;
    MpiWorldSize groupSize_;
    Block sharedCandidate_;
    SharedStopSignal* sharedStopSignal_;
    std::exception_ptr localError_;
};

} // namespace

MiningResult Miner::tryMine(const Block& candidate) const {
    std::unique_ptr<PreparedMining> session = prepareMining(candidate);
    session->start();
    MiningResult localResult = session->joinWorkers();
    session->synchronize();
    return session->selectProof(std::move(localResult));
}

std::unique_ptr<PreparedMining> SequentialMiner::prepareMining(const Block& candidate) const {
    return std::make_unique<SequentialMining>(candidate, range());
}

std::unique_ptr<PreparedMining> ThreadedMiner::prepareMining(const Block& candidate) const {
    return std::make_unique<WorkerPoolMining>(candidate, workerCount_, range());
}

std::unique_ptr<PreparedMining> MPIMiner::prepareMining(const Block& candidate) const {
    int initialized = 0;
    int finalized = 0;
    checkMpi(MPI_Initialized(&initialized), "MPI_Initialized");
    checkMpi(MPI_Finalized(&finalized), "MPI_Finalized");
    if (!initialized || finalized)
        throw std::logic_error("MPI is not initialized or is finalized");

    int providedThreadLevel = MPI_THREAD_SINGLE;
    checkMpi(MPI_Query_thread(&providedThreadLevel), "MPI_Query_thread");
    if (providedThreadLevel < MPI_THREAD_FUNNELED)
        throw std::logic_error("MPI_THREAD_FUNNELED is required for MPI mining");
    int isMainThread = 0;
    checkMpi(MPI_Is_thread_main(&isMainThread), "MPI_Is_thread_main");
    if (!isMainThread) throw std::logic_error("Only the MPI coordinator thread may prepare MPI mining");

    int mpiRank = -1;
    int mpiGroupSize = 0;
    checkMpi(MPI_Comm_rank(communicator_, &mpiRank), "MPI_Comm_rank(subgroup)");
    checkMpi(MPI_Comm_size(communicator_, &mpiGroupSize), "MPI_Comm_size(subgroup)");
    if (mpiRank < 0 || mpiGroupSize <= 0
        || static_cast<std::uint64_t>(mpiGroupSize) > std::numeric_limits<MpiWorldSize>::max())
        throw std::runtime_error("MPI returned an invalid subgroup rank or size");
    if (static_cast<MpiRank>(mpiRank) != rank_ || static_cast<MpiWorldSize>(mpiGroupSize) != groupSize_)
        throw std::logic_error("rank or size does not match the mining subgroup");

    const Block sharedCandidate = groupSize_ == 1
        ? candidate : broadcastBlock(candidate, 0, rank_, communicator_);
    if (!sharedCandidate.hasValidDifficulty())
        throw std::invalid_argument("Difficulty must be between 0 and 64");

    const auto& baseRange = range();
    const std::uint64_t rankOffset = checkedMultiply(
        static_cast<std::uint64_t>(rank_), baseRange.stride, "MPI nonce start overflow");
    const std::uint64_t localStride = checkedMultiply(
        static_cast<std::uint64_t>(groupSize_), baseRange.stride, "MPI nonce stride overflow");
    const NonceRange localRange {
        checkedAdd(baseRange.start, rankOffset, "MPI nonce start overflow"),
        localStride,
        baseRange.limit
    };

    auto workers = std::make_unique<WorkerPoolMining>(sharedCandidate, workerCount_, localRange,
                                                       groupSize_ == 1 ? nullptr : sharedStopSignal_, rank_);
    return std::make_unique<MpiMining>(std::move(workers), communicator_, completionCommunicator_,
                                       rank_, groupSize_, sharedCandidate, sharedStopSignal_);
}