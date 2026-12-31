#include <chrono>
#include <cstddef>
#include <iostream>
#include <limits>
#include <memory>
#include <mpi.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include "Blockchain.hpp"
#include "Config.hpp"
#include "MinerFactory.hpp"
#include "Separators.hpp"

namespace {

struct MinerCreator {
    MpiRank rank;
    MpiWorldSize worldSize;

    [[nodiscard]] std::unique_ptr<Miner> operator()(const SequentialMiningSettings& settings) const {
        return MinerFactory::create(settings);
    }

    [[nodiscard]] std::unique_ptr<Miner> operator()(const ThreadedMiningSettings& settings) const {
        return MinerFactory::create(settings);
    }

    [[nodiscard]] std::unique_ptr<Miner> operator()(const MpiMiningSettings& settings) const {
        return MinerFactory::create(settings, MPI_COMM_WORLD, MPI_COMM_WORLD, rank, worldSize);
    }
};

} // namespace

int main(int argc, char* argv[]) {
    using namespace std::chrono;

    bool mpiInitialized = false;
    MpiRank rank = 0;
    MpiWorldSize worldSize = 1;

    try {
        const Config cfg = parseConfig(static_cast<std::size_t>(argc), argv);
        const std::uint8_t initialDifficulty = cfg.initialDifficulty;
        const std::size_t blockCount         = cfg.blockCount;
        const std::size_t workerCount        = miningWorkerCount(cfg.miningStrategy);
        const bool mpiSelected = std::holds_alternative<MpiMiningSettings>(cfg.miningStrategy);

        if (mpiSelected) {
            int providedThreadLevel = MPI_THREAD_SINGLE;
            const int initError = MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &providedThreadLevel);
            if (initError != MPI_SUCCESS)
                throw std::runtime_error("MPI_Init_thread failed");
            mpiInitialized = true;

            if (providedThreadLevel < MPI_THREAD_FUNNELED)
                throw std::runtime_error("MPI_THREAD_FUNNELED not provided");
            if (MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN) != MPI_SUCCESS)
                throw std::runtime_error("Could not set MPI_ERRORS_RETURN on MPI_COMM_WORLD");

            int mpiRank = 0;
            int mpiWorldSize = 0;

            if (MPI_Comm_rank(MPI_COMM_WORLD, &mpiRank) != MPI_SUCCESS ||
                MPI_Comm_size(MPI_COMM_WORLD, &mpiWorldSize) != MPI_SUCCESS)
                throw std::runtime_error("Could not get MPI rank and world size");
            if (mpiRank < 0 || mpiWorldSize <= 0 ||
                static_cast<std::uint64_t>(mpiWorldSize) > std::numeric_limits<MpiWorldSize>::max())
                throw std::runtime_error("MPI returned an invalid rank or world size");
            rank = static_cast<MpiRank>(mpiRank);
            worldSize = static_cast<MpiWorldSize>(mpiWorldSize);
        }

        Blockchain chain(initialDifficulty);
        const std::unique_ptr<Miner> miner =
            std::visit(MinerCreator{rank, worldSize}, cfg.miningStrategy);
        steady_clock::duration elapsed{};

        if (rank == 0) {
            std::cout
                << separators::separator_major << '\n'
                << "LOOPCHAIN – CORE" << '\n'
                << separators::separator_minor << '\n'
                << "• Blockchain Input Parameters"
                << ": mode = " << miningStrategyName(cfg.miningStrategy)
                << ", initial difficulty = " << static_cast<std::uint32_t>(initialDifficulty)
                << ", blocks = " << blockCount
                << ", threads = " << workerCount;
            if (mpiSelected)
                std::cout << ", MPI processes = " << worldSize;
        }

        for (std::size_t i = 0; i < blockCount; ++i) {
            Block candidate;
            if (rank == 0) {
                const auto timestamp = static_cast<std::int64_t>(
                    duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
                candidate = chain.createCandidate("Loan " + std::to_string(i + 1), timestamp);
            }

            const time_point<steady_clock> start = steady_clock::now();
            const Block block = miner->mine(candidate);
            elapsed += steady_clock::now() - start;

            if (rank == 0) {
                if (!chain.appendBlock(block))
                    throw std::runtime_error("Mined block rejected");

                std::cout << std::endl
                    << "• Block" << block.index
                    << ": data = " << block.data
                    << ", hash = " << block.hash
                    << ", nonce = " << block.nonce
                    << ", difficulty = " << static_cast<std::uint32_t>(block.difficulty)
                    << ", timestamp = " << block.timestamp;
            }
        }

        std::uint32_t exitCode = 0;
        if (rank == 0) {
            const bool valid = chain.validateChain();
            std::cout
                << '\n'
                << "• Blockchain Work Summary"
                << ": blocks = " << blockCount
                << ", mining_us = " << duration_cast<microseconds>(elapsed).count()
                << ", valid = " << valid << '\n'
                << separators::separator_major;
            exitCode = valid ? 0 : 1;
        }

        if (mpiInitialized) {
            if (MPI_Bcast(&exitCode, 1, MPI_UINT32_T, 0, MPI_COMM_WORLD) != MPI_SUCCESS)
                throw std::runtime_error("MPI_Bcast(exit status) failed");
            if (MPI_Finalize() != MPI_SUCCESS)
                throw std::runtime_error("MPI_Finalize failed");
            mpiInitialized = false;
        }

        return static_cast<int>(exitCode);
    } catch (const std::exception& e) {
        if (mpiInitialized)
            std::cerr << "[MPI rank " << rank << "] " << e.what() << '\n';
        else
            std::cerr << e.what() << '\n' << usageString();
        if (mpiInitialized)
            MPI_Abort(MPI_COMM_WORLD, 1);
        return 1;
    }
}
