#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <mpi.h>
#include "Blockchain.hpp"
#include "Config.hpp"
#include "MinerFactory.hpp"
#include "Separators.hpp"

int main(int argc, char* argv[]) {
    using namespace std::chrono;

    bool mpiInitialized = false;
    int rank = 0;
    int worldSize = 1;
    try {
        const Config cfg = parseConfig(argc, argv);
        const std::uint8_t initialDifficulty = cfg.initialDifficulty;
        const std::size_t blockCount        = cfg.blockCount;
        const std::size_t workerCount       = cfg.workerCount;

        if (cfg.mode == Mode::MPI) {
            int providedThreadLevel = MPI_THREAD_SINGLE;
            const int initError = MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &providedThreadLevel);
            if (initError != MPI_SUCCESS)
                throw std::runtime_error("MPI_Init_thread failed");
            mpiInitialized = true;

            if (providedThreadLevel < MPI_THREAD_FUNNELED)
                throw std::runtime_error("MPI_THREAD_FUNNELED not provided");
            if (MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN) != MPI_SUCCESS)
                throw std::runtime_error("Could not set MPI_ERRORS_RETURN on MPI_COMM_WORLD");
            if (MPI_Comm_rank(MPI_COMM_WORLD, &rank) != MPI_SUCCESS ||
                MPI_Comm_size(MPI_COMM_WORLD, &worldSize) != MPI_SUCCESS)
                throw std::runtime_error("Could not get MPI rank and world size");
        }

        Blockchain chain(initialDifficulty);
        const std::unique_ptr<Miner> miner = MinerFactory::create(cfg.mode, workerCount, rank, worldSize);
        steady_clock::duration elapsed{};

        if (rank == 0) {
            std::cout
                << separators::separator_major << '\n'
                << "LOOPCHAIN – CORE" << '\n'
                << separators::separator_minor << '\n'
                << "• Blockchain Input Parameters"
                << ": mode = " << modeToString(cfg.mode)
                << ", initial difficulty = " << static_cast<unsigned int>(initialDifficulty)
                << ", blocks = " << blockCount
                << ", threads = " << workerCount;
            if (cfg.mode == Mode::MPI)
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
                    << ", difficulty = " << static_cast<unsigned int>(block.difficulty)
                    << ", timestamp = " << block.timestamp;
            }
        }

        int exitCode = 0;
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
            if (MPI_Bcast(&exitCode, 1, MPI_INT, 0, MPI_COMM_WORLD) != MPI_SUCCESS)
                throw std::runtime_error("MPI_Bcast(exit status) failed");
            if (MPI_Finalize() != MPI_SUCCESS)
                throw std::runtime_error("MPI_Finalize failed");
            mpiInitialized = false;
        }

        return exitCode;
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
