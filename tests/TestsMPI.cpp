#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <filesystem>
#include <functional>
#include <iostream>
#include <limits>
#include <mpi.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "ActiveEnergyReduction.hpp"
#include "Block.hpp"
#include "BlockSerialization.hpp"
#include "Miner.hpp"
#include "Separators.hpp"
#include "SharedStopSignal.hpp"
#include "TestReporting.hpp"

namespace {

constexpr std::array mpiTestNames{
    "Constructor Validation",
    "Candidate Broadcast and Mining",
    "Shared Stop Signal",
    "Nonce Range Exhaustion",
    "Six-Rank Subgroup Orchestration"
};

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void checkMpi(int errorCode, const char* operation) {
    if (errorCode == MPI_SUCCESS) return;

    char errorText[MPI_MAX_ERROR_STRING]{};
    int textLength = 0;
    MPI_Error_string(errorCode, errorText, &textLength);
    throw std::runtime_error(std::string(operation) + " failed: "
        + std::string(errorText, static_cast<std::size_t>(textLength)));
}

void checkAllRanks(bool localCondition, const char* message) {
    std::uint32_t local = localCondition ? 1U : 0U;
    std::uint32_t all = 0;
    checkMpi(MPI_Allreduce(&local, &all, 1, MPI_UINT32_T, MPI_MIN, MPI_COMM_WORLD),
        "MPI_Allreduce(test assertion)");
    check(all == 1U, message);
}

std::unique_ptr<SharedStopSignal> createSharedStopSignal(const MpiRank rank) {
    std::string name = rank == 0 ? SharedStopSignal::uniqueName() : std::string{};
    std::uint64_t nameLength = name.size();
    checkMpi(MPI_Bcast(&nameLength, 1, MPI_UINT64_T, 0, MPI_COMM_WORLD),
             "MPI_Bcast(shared signal name size)");
    check(nameLength > 0 && nameLength <= static_cast<std::uint64_t>(std::numeric_limits<int>::max()),
          "Shared signal name has an invalid size");
    std::vector<char> nameBuffer(static_cast<std::size_t>(nameLength));
    if (rank == 0) std::copy(name.begin(), name.end(), nameBuffer.begin());
    checkMpi(MPI_Bcast(nameBuffer.data(), static_cast<int>(nameLength), MPI_CHAR, 0, MPI_COMM_WORLD),
             "MPI_Bcast(shared signal name)");
    name.assign(nameBuffer.begin(), nameBuffer.end());

    std::unique_ptr<SharedStopSignal> signal;
    int created = 1;
    if (rank == 0) {
        try {
            signal = SharedStopSignal::create(name);
        } catch (const std::exception& error) {
            std::cerr << "[MPI rank 0] Could not create shared stop signal: " << error.what() << '\n';
            created = 0;
        }
    }
    checkMpi(MPI_Bcast(&created, 1, MPI_INT, 0, MPI_COMM_WORLD),
             "MPI_Bcast(shared signal creation status)");
    check(created != 0, "Could not create the shared stop signal");

    int localOpenFailure = 0;
    if (rank != 0) {
        try {
            signal = SharedStopSignal::open(name);
        } catch (...) {
            localOpenFailure = 1;
        }
    }
    int anyOpenFailure = 0;
    checkMpi(MPI_Allreduce(&localOpenFailure, &anyOpenFailure, 1, MPI_INT, MPI_MAX, MPI_COMM_WORLD),
             "MPI_Allreduce(shared signal open status)");
    if (anyOpenFailure) {
        if (rank == 0) SharedStopSignal::unlinkName(name);
        throw std::runtime_error("An MPI rank could not open the shared stop signal");
    }
    if (rank == 0) SharedStopSignal::unlinkName(name);
    return signal;
}

void testCandidateBroadcastAndRepeatedMining(MpiRank rank, MpiWorldSize worldSize) {
    auto sharedStopSignal = createSharedStopSignal(rank);
    MPIMiner miner(2, MPI_COMM_WORLD, MPI_COMM_WORLD, rank, worldSize, {}, sharedStopSignal.get());

    // Rank 0 supplies the real candidate. Other ranks intentionally pass
    // different data: MPIMiner must replace it with rank 0's broadcast.
    for (std::uint64_t round = 0; round < 3; ++round) {
        if (rank == 0) sharedStopSignal->reset();
        checkMpi(MPI_Barrier(MPI_COMM_WORLD), "MPI_Barrier(shared signal reset)");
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
            && sharedStopSignal->winningRank() < worldSize
            && block.hash == block.calculateHash()
            && block.meetsDifficulty(block.hash);

        checkAllRanks(valid, "MPI mining returned an invalid or inconsistent block");

        // Compare the complete serialized result against rank 0's result.
        // This verifies that all ranks received exactly the same block.
        std::vector<std::uint8_t> expected = rank == 0 ? packBlock(block) : std::vector<std::uint8_t>{};
        std::uint64_t expectedSize = (expected.size());
        checkMpi(MPI_Bcast(&expectedSize, 1, MPI_UINT64_T, 0, MPI_COMM_WORLD),
            "MPI_Bcast(test block size)");
        if (rank != 0) expected.resize(expectedSize);
        check(expectedSize <= static_cast<std::uint64_t>(std::numeric_limits<int>::max()),
              "Serialized MPI test block is unexpectedly large");
        checkMpi(MPI_Bcast(expected.data(), static_cast<int>(expectedSize), MPI_BYTE, 0, MPI_COMM_WORLD),
            "MPI_Bcast(test block data)");

        const std::vector<uint8_t> actual = packBlock(block);
        checkAllRanks(actual == expected, "MPI ranks received different winning blocks");
    }
}

void testRemoteStopCancellation(MpiRank rank, MpiWorldSize worldSize) {
    check(worldSize == 6, "Shared stop cancellation test requires exactly six ranks");
    auto sharedStopSignal = createSharedStopSignal(rank);
    if (rank == 0) sharedStopSignal->reset();
    checkMpi(MPI_Barrier(MPI_COMM_WORLD), "MPI_Barrier(shared cancellation reset)");

    MPIMiner miner(1, MPI_COMM_WORLD, MPI_COMM_WORLD, rank, worldSize, {}, sharedStopSignal.get());
    Block candidate;
    if (rank == 0)
        candidate = Block(1, 1700000150, "shared stop cancellation", "previous-hash", 64);
    std::unique_ptr<PreparedMining> session = miner.prepareMining(candidate);
    checkMpi(MPI_Barrier(MPI_COMM_WORLD), "MPI_Barrier(shared cancellation start)");
    session->start();

    std::thread stopThread;
    if (rank == 0) {
        stopThread = std::thread([&sharedStopSignal] {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            sharedStopSignal->requestStop();
        });
    }
    MiningResult localResult = session->joinWorkers();
    if (stopThread.joinable()) stopThread.join();
    checkAllRanks(sharedStopSignal->isStopped(), "Remote stop request was not visible to every MPI rank");
    session->synchronize();

    bool reportedExhaustion = false;
    try {
        (void)session->selectProof(std::move(localResult));
    } catch (const std::overflow_error&) {
        reportedExhaustion = true;
    }
    checkAllRanks(reportedExhaustion, "Cancelled MPI mining did not report the missing proof on every rank");
}

void testNonceRangeExhaustion(MpiRank rank, MpiWorldSize worldSize) {
    constexpr std::size_t workers = 2;

    // The total range contains exactly one starting nonce for every local
    // worker across all ranks. Difficulty 64 makes a solution practically
    // impossible; the test verifies the collective exhaustion path.
    const std::uint64_t totalWorkers =
        static_cast<std::uint64_t>(worldSize) * static_cast<std::uint64_t>(workers);
    const NonceRange tinyRange{0, 1, totalWorkers - 1};
    MPIMiner miner(workers, MPI_COMM_WORLD, MPI_COMM_WORLD, rank, worldSize, tinyRange);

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

void testInvalidConstructorArguments(MpiRank rank, MpiWorldSize worldSize) {
    bool rejectedZeroWorkers = false;
    try {
        MPIMiner invalid(0, MPI_COMM_WORLD, MPI_COMM_WORLD, rank, worldSize);
    } catch (const std::invalid_argument&) {
        rejectedZeroWorkers = true;
    }
    check(rejectedZeroWorkers, "MPIMiner accepted zero local workers");

    bool rejectedInvalidRank = false;
    try {
        MPIMiner invalid(1, MPI_COMM_WORLD, MPI_COMM_WORLD, worldSize, worldSize);
    } catch (const std::invalid_argument&) {
        rejectedInvalidRank = true;
    }
    check(rejectedInvalidRank, "MPIMiner accepted an out-of-range rank");
}

void testSubgroupOrchestration(const MpiRank rank, const MpiWorldSize worldSize) {
    check(worldSize == 6, "Subgroup orchestration test requires exactly six world ranks");
    constexpr std::array<std::size_t, 4> subgroupSizes{1, 2, 4, 6};
    auto sharedStopSignal = createSharedStopSignal(rank);

    for (const std::size_t subgroupSize : subgroupSizes) {
        if (rank == 0) sharedStopSignal->reset();
        checkMpi(MPI_Barrier(MPI_COMM_WORLD), "MPI_Barrier(test shared signal reset)");
        MPI_Comm subgroup = MPI_COMM_NULL;
        const int color = rank < subgroupSize ? 0 : MPI_UNDEFINED;
        checkMpi(MPI_Comm_split(MPI_COMM_WORLD, color, static_cast<int>(rank), &subgroup),
                 "MPI_Comm_split(test subgroup)");

        if (rank < subgroupSize) {
            int subgroupRank = -1;
            int actualSize = 0;
            checkMpi(MPI_Comm_rank(subgroup, &subgroupRank), "MPI_Comm_rank(test subgroup)");
            checkMpi(MPI_Comm_size(subgroup, &actualSize), "MPI_Comm_size(test subgroup)");
            check(subgroupRank == static_cast<int>(rank), "Subgroup rank must follow world-rank order");
            check(actualSize == static_cast<int>(subgroupSize), "Unexpected subgroup size");

            const ActiveEnergyTotal totalEnergy = sumActiveRankEnergy(
                static_cast<double>(subgroupRank + 1), subgroup);
            const double expectedEnergy = static_cast<double>(subgroupSize * (subgroupSize + 1) / 2);
            check(totalEnergy.available && totalEnergy.joules == expectedEnergy,
                  "Active-rank process energies must be summed only within the subgroup");
            const std::optional<double> localEnergy = subgroupRank == 0
                ? std::nullopt : std::optional<double>(static_cast<double>(subgroupRank + 1));
            const ActiveEnergyTotal unavailableEnergy = sumActiveRankEnergy(localEnergy, subgroup);
            check(!unavailableEnergy.available,
                  "A missing active-rank energy reading must make the subgroup total unavailable");

            const std::size_t workers = 12 / subgroupSize;
            MPIMiner miner(workers, subgroup,
                           subgroupSize == 6 ? MPI_COMM_WORLD : subgroup,
                           static_cast<MpiRank>(subgroupRank), static_cast<MpiWorldSize>(actualSize),
                           {}, sharedStopSignal.get());
            Block candidate;
            if (rank == 0)
                candidate = Block(1, 1700000200, "subgroup test", "previous-hash", 1);
            const MiningResult result = miner.tryMine(candidate);
            check(result.found && result.block.meetsDifficulty(result.block.calculateHash()),
                  "A subgroup did not select a valid proof");
            checkMpi(MPI_Comm_free(&subgroup), "MPI_Comm_free(test subgroup)");
        } else {
            int releaseValue = 0;
            const int tag = 800 + static_cast<int>(subgroupSize * 6 + rank);
            checkMpi(MPI_Recv(&releaseValue, 1, MPI_INT, 0, tag, MPI_COMM_WORLD, MPI_STATUS_IGNORE),
                     "MPI_Recv(test RELEASE)");
            check(releaseValue == static_cast<int>(subgroupSize), "Received an invalid RELEASE message");
        }

        if (rank == 0) {
            for (std::size_t idleRank = subgroupSize; idleRank < worldSize; ++idleRank) {
                const int releaseValue = static_cast<int>(subgroupSize);
                const int tag = 800 + static_cast<int>(subgroupSize * 6 + idleRank);
                checkMpi(MPI_Send(&releaseValue, 1, MPI_INT, static_cast<int>(idleRank), tag, MPI_COMM_WORLD),
                         "MPI_Send(test RELEASE)");
            }
        }
        if (subgroupSize != 6)
            checkMpi(MPI_Barrier(MPI_COMM_WORLD), "MPI_Barrier(test subgroup release)");

        const std::uint32_t winnerRank = sharedStopSignal->winningRank();
        if (subgroupSize == 1)
            checkAllRanks(winnerRank == SharedStopSignal::noWinner,
                          "A single-rank MPI run should not publish through the shared stop signal");
        else
            checkAllRanks(winnerRank < subgroupSize,
                          "A multi-rank MPI run did not publish its winner through the shared stop signal");
    }
}

struct MpiTest {
    std::string name;
    std::function<void()> function;
    bool passed = false;
};

void runMpiTest(MpiTest& test, MpiRank rank) {
    std::uint32_t localFailure = 0;
    try {
        test.function();
    } catch (const std::exception& error) {
        localFailure = 1;
        std::cerr << "[MPI rank " << rank << "] " << test.name << ": " << error.what() << '\n';
    } catch (...) {
        localFailure = 1;
        std::cerr << "[MPI rank " << rank << "] " << test.name << ": Unknown exception\n";
    }

    std::uint32_t globalFailure = 0;
    checkMpi(MPI_Allreduce(&localFailure, &globalFailure, 1, MPI_UINT32_T, MPI_MAX, MPI_COMM_WORLD),
        "MPI_Allreduce(test result)");
    test.passed = globalFailure == 0;
}

void printMpiTestReport(
    const MpiWorldSize worldSize,
    const std::array<std::uint32_t, mpiTestNames.size()>& testResults
) {
    std::size_t longestName = 0;
    for (const char* name : mpiTestNames) longestName = std::max(longestName, std::string(name).size());

    std::cout
        << separators::separator_major << '\n'
        << "LOOPCHAIN – TESTS: MPI (" << worldSize << " PROCESSES)" << '\n'
        << separators::separator_minor << '\n';

    std::size_t passedTests = 0;
    const std::size_t outputLength = test_reporting::defaultOutputLength(longestName);
    for (std::size_t i = 0; i < mpiTestNames.size(); ++i) {
        const bool passed = testResults[i] != 0;
        if (passed) ++passedTests;
        std::cout << test_reporting::formatTestLine(
            mpiTestNames[i], passed ? "SUCCESS" : "FAILURE", outputLength, longestName) << '\n';
    }

    std::cout
        << separators::separator_minor << '\n'
        << "• Tests Passed: " << passedTests << '/' << mpiTestNames.size() << '\n'
        << separators::separator_major << std::flush;
}

int runMpiTests(
    const MpiRank rank,
    const MpiWorldSize worldSize,
    std::array<std::uint32_t, mpiTestNames.size()>& testResults,
    const bool printReport
) {
    std::vector<MpiTest> tests{
        {mpiTestNames[0], [&] {
            check(worldSize >= 2, "MPI tests require at least two ranks");
            testInvalidConstructorArguments(rank, worldSize);
        }},
        {mpiTestNames[1], [&] {
            testCandidateBroadcastAndRepeatedMining(rank, worldSize);
        }},
        {mpiTestNames[2], [&] {
            testRemoteStopCancellation(rank, worldSize);
        }},
        {mpiTestNames[3], [&] {
            testNonceRangeExhaustion(rank, worldSize);
        }},
        {mpiTestNames[4], [&] {
            testSubgroupOrchestration(rank, worldSize);
        }}
    };

    for (MpiTest& test : tests) runMpiTest(test, rank);

    std::size_t passedTests = 0;
    for (std::size_t i = 0; i < tests.size(); ++i) {
        testResults[i] = tests[i].passed ? 1U : 0U;
        if (tests[i].passed) ++passedTests;
    }

    if (rank == 0 && printReport) printMpiTestReport(worldSize, testResults);
    return passedTests == tests.size() ? 0 : 1;
}

int runSpawnedTests(const std::string& executablePath) {
    constexpr std::array processCounts{6};
    constexpr std::size_t reportSize = mpiTestNames.size() + 1;
    bool firstProcessCount = true;

    for (const int processCount : processCounts) {
        MPI_Comm workers = MPI_COMM_NULL;
        checkMpi(MPI_Comm_spawn(
            executablePath.c_str(), MPI_ARGV_NULL, processCount, MPI_INFO_NULL,
            0, MPI_COMM_SELF, &workers, MPI_ERRCODES_IGNORE), "MPI_Comm_spawn(test workers)");

        std::array<std::uint32_t, reportSize> childReport{};
        checkMpi(
            MPI_Bcast(childReport.data(), childReport.size(), MPI_UINT32_T, 0, workers),
            "MPI_Bcast(child test status)"
        );
        std::array<std::uint32_t, mpiTestNames.size()> testResults{};
        std::copy(childReport.begin() + 1, childReport.end(), testResults.begin());

        if (firstProcessCount) {
            firstProcessCount = false;
        } else std::cout << "\n\n";
        printMpiTestReport(processCount, testResults);

        checkMpi(MPI_Comm_disconnect(&workers), "MPI_Comm_disconnect(test workers)");
        if (childReport[0] != 0) return static_cast<int>(childReport[0]);
    }

    return 0;
}

} // namespace

int main(int argc, char* argv[]) {
    int provided = MPI_THREAD_SINGLE;
    const int initError = MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);
    if (initError != MPI_SUCCESS) {
        std::cerr << "MPI_Init_thread failed\n";
        return 1;
    }

    int mpiRank = 0;
    int mpiWorldSize = 1;
    MPI_Comm parent = MPI_COMM_NULL;

    try {
        check(provided >= MPI_THREAD_FUNNELED,
              "MPI implementation did not provide MPI_THREAD_FUNNELED");
        checkMpi(MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN),
            "MPI_Comm_set_errhandler(MPI_COMM_WORLD)");
        checkMpi(MPI_Comm_rank(MPI_COMM_WORLD, &mpiRank), "MPI_Comm_rank");
        checkMpi(MPI_Comm_size(MPI_COMM_WORLD, &mpiWorldSize), "MPI_Comm_size");
        checkMpi(MPI_Comm_get_parent(&parent), "MPI_Comm_get_parent");
        check(mpiRank >= 0 && mpiWorldSize > 0, "MPI returned an invalid rank or world size");
        check(static_cast<std::uint64_t>(mpiWorldSize) <= std::numeric_limits<MpiWorldSize>::max(),
            "MPI world size exceeds the supported range");

        const MpiRank rank = mpiRank;
        const MpiWorldSize worldSize = mpiWorldSize;
        int exitCode;

        if (parent != MPI_COMM_NULL || worldSize > 1) {
            std::array<std::uint32_t, mpiTestNames.size()> testResults{};
            exitCode = runMpiTests(rank, worldSize, testResults, parent == MPI_COMM_NULL);
            if (parent != MPI_COMM_NULL) {
                std::array<std::uint32_t, mpiTestNames.size() + 1> childReport{};
                if (rank == 0) {
                    childReport[0] = exitCode;
                    std::ranges::copy(testResults.begin(), testResults.end(), childReport.begin() + 1);
                }
                checkMpi(MPI_Bcast(childReport.data(), static_cast<int>(childReport.size()), MPI_UINT32_T,
                    rank == 0 ? MPI_ROOT : MPI_PROC_NULL, parent), "MPI_Bcast(parent test status)");
                checkMpi(MPI_Comm_disconnect(&parent), "MPI_Comm_disconnect(parent)");
            }
        } else {
            const std::string executablePath = std::filesystem::canonical(argv[0]).string();
            exitCode = runSpawnedTests(executablePath);
        }

        checkMpi(MPI_Finalize(), "MPI_Finalize");
        return exitCode;
    } catch (const std::exception& e) {
        std::cerr << "[MPI rank " << mpiRank << "] " << e.what() << '\n';
        if (parent != MPI_COMM_NULL) {
            std::uint32_t childExitCode = 1;
            MPI_Bcast(&childExitCode, 1, MPI_UINT32_T,
                mpiRank == 0 ? MPI_ROOT : MPI_PROC_NULL, parent);
            MPI_Comm_disconnect(&parent);
        }
        MPI_Abort(MPI_COMM_WORLD, 1);
        return 1;
    }
}
