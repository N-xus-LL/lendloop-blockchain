#include <mpi.h>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include "Block.hpp"
#include "BlockSerialization.hpp"
#include "Miner.hpp"

namespace {

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void checkAllRanks(bool localCondition, const char* message) {
    int local = localCondition ? 1 : 0;
    int all = 0;
    const int error = MPI_Allreduce(&local, &all, 1, MPI_INT, MPI_MIN, MPI_COMM_WORLD);
    if (error != MPI_SUCCESS) {
        throw std::runtime_error("MPI_Allreduce failed while checking test result");
    }
    check(all == 1, message);
}

void testCandidateBroadcastAndRepeatedMining(int rank, int worldSize) {
    MPIMiner miner(2, rank, worldSize);

    // Rank 0 supplies the real candidate. Other ranks intentionally pass
    // different data: MPIMiner must replace it with rank 0's broadcast.
    for (std::uint64_t round = 0; round < 3; ++round) {
        Block candidate;
        if (rank == 0) {
            candidate = Block(
                round + 1,
                1700000000 + static_cast<std::int64_t>(round),
                "MPI candidate " + std::to_string(round),
                round == 0 ? "genesis-hash" : "previous-block-hash",
                1
            );
        } else {
            candidate = Block(
                999,
                -1,
                "intentionally different candidate",
                "not-the-real-previous-hash",
                1
            );
        }

        const MiningResult result = miner.tryMine(candidate);
        const Block& block = result.block;

        const bool valid = result.found
            && block.index == round + 1
            && block.timestamp == 1700000000 + static_cast<std::int64_t>(round)
            && block.data == "MPI candidate " + std::to_string(round)
            && block.previousHash == (round == 0 ? "genesis-hash" : "previous-block-hash")
            && block.difficulty == 1
            && block.nonce == result.nonce
            && block.hash == block.calculateHash()
            && block.meetsDifficulty(block.hash);

        checkAllRanks(valid, "MPI mining returned an invalid or inconsistent block");

        // Compare the complete serialized result against rank 0's result.
        // This verifies that all ranks received exactly the same block.
        std::vector<std::uint8_t> expected = rank == 0 ? packBlock(block) : std::vector<std::uint8_t>{};
        std::uint64_t expectedSize = static_cast<std::uint64_t>(expected.size());
        MPI_Bcast(&expectedSize, 1, MPI_UINT64_T, 0, MPI_COMM_WORLD);
        if (rank != 0) {
            expected.resize(static_cast<std::size_t>(expectedSize));
        }
        check(expectedSize <= static_cast<std::uint64_t>(std::numeric_limits<int>::max()),
              "Serialized MPI test block is unexpectedly large");
        MPI_Bcast(expected.data(), static_cast<int>(expectedSize), MPI_BYTE, 0, MPI_COMM_WORLD);

        const auto actual = packBlock(block);
        checkAllRanks(actual == expected, "MPI ranks received different winning blocks");
    }
}

void testNonceRangeExhaustion(int rank, int worldSize) {
    constexpr std::size_t workers = 2;

    // The total range contains exactly one starting nonce for every local
    // worker across all ranks. Difficulty 64 makes a solution practically
    // impossible; the test verifies the collective exhaustion path.
    const std::uint64_t totalWorkers =
        static_cast<std::uint64_t>(worldSize) * static_cast<std::uint64_t>(workers);
    const NonceRange tinyRange{0, 1, totalWorkers - 1};
    MPIMiner miner(workers, rank, worldSize, tinyRange);

    Block candidate;
    if (rank == 0) {
        std::uint64_t salt = 0;
        bool anySolution = false;
        do {
            candidate = Block(
                1, 1700000100,
                "exhaustion test " + std::to_string(salt++),
                "previous-hash", 64
            );
            anySolution = false;
            for (std::uint64_t nonce = 0; nonce < totalWorkers; ++nonce) {
                const auto hash = candidate.calculateHashForNonce(nonce);
                if (candidate.meetsDifficulty(hash)) {
                    anySolution = true;
                    break;
                }
            }
        } while (anySolution);
    }

    bool threwExpected = false;
    try {
        (void)miner.tryMine(candidate);
    } catch (const std::overflow_error&) {
        threwExpected = true;
    }

    checkAllRanks(threwExpected, "MPI miner did not report nonce-range exhaustion on every rank");
}

void testInvalidConstructorArguments(int rank, int worldSize) {
    bool rejectedZeroWorkers = false;
    try {
        MPIMiner invalid(0, rank, worldSize);
    } catch (const std::invalid_argument&) {
        rejectedZeroWorkers = true;
    }
    check(rejectedZeroWorkers, "MPIMiner accepted zero local workers");

    bool rejectedInvalidRank = false;
    try {
        MPIMiner invalid(1, worldSize, worldSize);
    } catch (const std::invalid_argument&) {
        rejectedInvalidRank = true;
    }
    check(rejectedInvalidRank, "MPIMiner accepted an out-of-range rank");
}

} // namespace

int main(int argc, char* argv[]) {
    int provided = MPI_THREAD_SINGLE;
    const int initError = MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);
    if (initError != MPI_SUCCESS) {
        std::cerr << "MPI_Init_thread failed\n";
        return 1;
    }

    int rank = 0;
    int worldSize = 1;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &worldSize);

    try {
        check(provided >= MPI_THREAD_FUNNELED,
              "MPI implementation did not provide MPI_THREAD_FUNNELED");
        check(worldSize >= 2, "Run this test with at least two MPI processes");

        testInvalidConstructorArguments(rank, worldSize);
        testCandidateBroadcastAndRepeatedMining(rank, worldSize);
        testNonceRangeExhaustion(rank, worldSize);

        if (rank == 0) {
            std::cout << "All MPI miner checks passed with "
                      << worldSize << " processes.\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "[MPI rank " << rank << "] " << e.what() << '\n';
        MPI_Abort(MPI_COMM_WORLD, 1);
        return 1;
    }

    MPI_Finalize();
    return 0;
}
