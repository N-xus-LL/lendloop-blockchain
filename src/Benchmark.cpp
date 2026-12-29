#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mpi.h>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include "Blockchain.hpp"
#include "EnergyMonitor.hpp"
#include "MeasurementCache.hpp"
#include "MeasurementStats.hpp"
#include "MinerFactory.hpp"
#include "Separators.hpp"

namespace {

struct Options {
    std::string mode = "both";
    std::size_t repetitions = 25;
    std::uint8_t difficulty = 6;
    std::uint8_t adaptiveDifficulty = 5;
    std::size_t adaptiveBlocks = 11;
    std::size_t workers = std::max(1u, std::thread::hardware_concurrency());
    bool noEnergy = false;
    bool cached = false;
    bool help = false;
    std::optional<std::string> csvPath;
};

struct HostTopology {
    bool isEnergyLeader = false;
    std::size_t hostCount = 1;
};

struct RunResult {
    std::uint64_t miningMicroseconds = 0;
    std::optional<double> energyJoules;
    std::vector<std::uint8_t> difficulties;
};

std::string usage() {
    return
        "Usage: loopchain-measure [options]\n"
        "  --mode threads|mpi|both     Strategy to compare against sequential (default: both)\n"
        "  --repetitions N             Trials per strategy and scenario (default: 25)\n"
        "  --difficulty N              Fixed-difficulty scenario, 0..64 (default: 6)\n"
        "  --adaptive-difficulty N     Initial adaptive difficulty (default: fixed difficulty - 1)\n"
        "  --adaptive-blocks N         Adaptive blocks, at least 11 (default: 11)\n"
        "  --workers N                 Threads per local miner/MPI rank (default: hardware concurrency)\n"
        "  --no-energy                 Skip OS energy sampling\n"
        "  --cached                    Reuse a complete matching CSV cache if available\n"
        "  --csv PATH                  Cache file path (default: configuration-derived CSV)\n"
        "  --help                      Show this help\n\n"
        "MPI mode must be launched with mpirun/mpiexec; its world size comes from the launcher.\n";
}

std::uint64_t parseUnsigned(const std::string_view value, const std::string_view option) {
    std::uint64_t parsed = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (error != std::errc{} || end != value.data() + value.size())
        throw std::invalid_argument(std::string(option) + " requires a non-negative integer");
    return parsed;
}

Options parseOptions(const int argc, char* argv[]) {
    Options options;
    bool adaptiveDifficultySet = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option(argv[i]);
        if (option == "--help") {
            options.help = true;
            continue;
        }
        if (option == "--no-energy") {
            options.noEnergy = true;
            continue;
        }
        if (option == "--cached") {
            options.cached = true;
            continue;
        }
        if (i + 1 >= argc)
            throw std::invalid_argument(std::string(option) + " requires a value");
        const std::string_view value(argv[++i]);
        if (option == "--mode") {
            if (value != "threads" && value != "mpi" && value != "both")
                throw std::invalid_argument("--mode must be threads, mpi, or both");
            options.mode = value;
        } else if (option == "--repetitions") {
            const std::uint64_t parsed = parseUnsigned(value, option);
            if (parsed == 0) throw std::invalid_argument("--repetitions must be positive");
            options.repetitions = static_cast<std::size_t>(parsed);
        } else if (option == "--difficulty") {
            const std::uint64_t parsed = parseUnsigned(value, option);
            if (parsed > 64) throw std::invalid_argument("--difficulty must be between 0 and 64");
            options.difficulty = static_cast<std::uint8_t>(parsed);
        } else if (option == "--adaptive-difficulty") {
            const std::uint64_t parsed = parseUnsigned(value, option);
            if (parsed > 64) throw std::invalid_argument("--adaptive-difficulty must be between 0 and 64");
            options.adaptiveDifficulty = static_cast<std::uint8_t>(parsed);
            adaptiveDifficultySet = true;
        } else if (option == "--adaptive-blocks") {
            const std::uint64_t parsed = parseUnsigned(value, option);
            if (parsed < Blockchain::difficultyAdjustmentInterval + 1)
                throw std::invalid_argument("--adaptive-blocks must be at least 11");
            options.adaptiveBlocks = static_cast<std::size_t>(parsed);
        } else if (option == "--workers") {
            const std::uint64_t parsed = parseUnsigned(value, option);
            if (parsed == 0) throw std::invalid_argument("--workers must be positive");
            options.workers = static_cast<std::size_t>(parsed);
        } else if (option == "--csv") {
            options.csvPath = value;
        } else {
            throw std::invalid_argument("Unknown option: " + std::string(option));
        }
    }
    if (!adaptiveDifficultySet)
        options.adaptiveDifficulty = options.difficulty == 0 ? 0 : static_cast<std::uint8_t>(options.difficulty - 1);
    return options;
}

void checkMpi(const int status, const char* operation) {
    if (status != MPI_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed");
}

HostTopology determineHostTopology(const int rank, const int worldSize) {
    std::array<char, MPI_MAX_PROCESSOR_NAME> localName{};
    int nameLength = 0;
    checkMpi(MPI_Get_processor_name(localName.data(), &nameLength), "MPI_Get_processor_name");

    std::vector<char> allNames(static_cast<std::size_t>(worldSize) * MPI_MAX_PROCESSOR_NAME, '\0');
    checkMpi(MPI_Allgather(localName.data(), MPI_MAX_PROCESSOR_NAME, MPI_CHAR,
                           allNames.data(), MPI_MAX_PROCESSOR_NAME, MPI_CHAR, MPI_COMM_WORLD),
             "MPI_Allgather(processor names)");

    std::map<std::string, int> hostLeaders;
    for (int currentRank = 0; currentRank < worldSize; ++currentRank) {
        const char* name = allNames.data() + static_cast<std::size_t>(currentRank) * MPI_MAX_PROCESSOR_NAME;
        hostLeaders.try_emplace(std::string(name), currentRank);
    }
    const std::string localHost(localName.data());
    return {hostLeaders.at(localHost) == rank, hostLeaders.size()};
}

std::unique_ptr<Miner> createMiner(
    const std::string_view mode,
    const std::size_t workers,
    const MpiRank rank,
    const MpiWorldSize worldSize
) {
    if (mode == "sequential")
        return MinerFactory::create(SequentialMiningSettings{});
    if (mode == "threads")
        return MinerFactory::create(ThreadedMiningSettings{workers});
    return MinerFactory::create(MpiMiningSettings{workers}, rank, worldSize);
}

bool shouldSampleEnergy(const std::string_view mode, const int rank, const bool isEnergyLeader) {
    if (mode != "mpi") return rank == 0;
#if defined(__APPLE__)
    return true;
#else
    return isEnergyLeader;
#endif
}

RunResult mineScenario(const std::string_view mode,
    const std::uint8_t initialDifficulty,
    const std::size_t blockCount,
    const std::size_t workers,
    const int rank,
    const MpiRank mpiRank,
    const MpiWorldSize worldSize,
    const bool isEnergyLeader,
    const bool noEnergy,
    EnergyMonitor& energyMonitor
) {
    const bool mpiMode = mode == "mpi";
    Blockchain chain(initialDifficulty);
    const std::unique_ptr<Miner> miner = createMiner(mode, workers, mpiRank, worldSize);

    bool energyStarted = false;
    if (!noEnergy && shouldSampleEnergy(mode, rank, isEnergyLeader)) {
        energyMonitor.begin_window("mining");
        energyStarted = true;
    }

    if (mpiMode) checkMpi(MPI_Barrier(MPI_COMM_WORLD), "MPI_Barrier(start mining)");
    std::uint64_t elapsedMicroseconds = 0;
    std::vector<std::uint8_t> difficulties;

    for (std::size_t i = 0; i < blockCount; ++i) {
        Block candidate;
        if (rank == 0) {
            const auto timestamp = static_cast<std::int64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
            candidate = chain.createCandidate("Measurement " + std::to_string(i + 1), timestamp);
        }

        const auto start = std::chrono::steady_clock::now();
        const Block block = miner->mine(candidate);
        elapsedMicroseconds += static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start).count());

        int accepted = 1;
        if (rank == 0) {
            accepted = chain.appendBlock(block) ? 1 : 0;
            difficulties.push_back(block.difficulty);
        }
        if (mpiMode)
            checkMpi(MPI_Bcast(&accepted, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(block validation)");
        if (!accepted) throw std::runtime_error("Mined block was rejected by the blockchain");
    }

    std::optional<double> energyJoules;
    if (energyStarted) {
        const EnergyMetrics metrics = energyMonitor.end_window("mining");
        if (metrics.cpu_total_mj)
            energyJoules = *metrics.cpu_total_mj / 1000.0;
    }

    int validChain = 1;
    if (rank == 0) validChain = chain.validateChain() ? 1 : 0;
    if (mpiMode)
        checkMpi(MPI_Bcast(&validChain, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(chain validation)");
    if (!validChain) throw std::runtime_error("Mined blockchain failed validation");

    return {elapsedMicroseconds, energyJoules, std::move(difficulties)};
}

void broadcastError(std::string& message, const int rank) {
    int length = rank == 0 ? static_cast<int>(std::min<std::size_t>(message.size(), 1023)) : 0;
    checkMpi(MPI_Bcast(&length, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(error length)");
    std::array<char, 1024> buffer{};
    if (rank == 0) std::copy_n(message.data(), length, buffer.data());
    checkMpi(MPI_Bcast(buffer.data(), length + 1, MPI_CHAR, 0, MPI_COMM_WORLD), "MPI_Bcast(error message)");
    message.assign(buffer.data(), static_cast<std::size_t>(length));
}

std::optional<RunResult> measureMode(
    const std::string_view mode,
    const std::uint8_t initialDifficulty,
    const std::size_t blockCount,
    const std::size_t workers,
    const int rank,
    const MpiRank mpiRank,
    const MpiWorldSize worldSize,
    const HostTopology topology,
    const bool noEnergy,
    EnergyMonitor& energyMonitor)
{
    if (mode != "mpi") {
        checkMpi(MPI_Barrier(MPI_COMM_WORLD), "MPI_Barrier(start local mode)");
        std::optional<RunResult> rootResult;
        std::string error;
        if (rank == 0) {
            try {
                rootResult = mineScenario(mode, initialDifficulty, blockCount, workers, rank, mpiRank, worldSize,
                                          topology.isEnergyLeader, noEnergy, energyMonitor);
            } catch (const std::exception& exception) {
                error = exception.what();
            }
        }

        int failed = rank == 0 && !error.empty() ? 1 : 0;
        checkMpi(MPI_Bcast(&failed, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(local-mode status)");
        if (failed) {
            broadcastError(error, rank);
            throw std::runtime_error(error);
        }

        return rootResult;
    }

    RunResult localResult = mineScenario(
        mode, initialDifficulty, blockCount, workers, rank, mpiRank, worldSize,
        topology.isEnergyLeader, noEnergy, energyMonitor
    );
    std::uint64_t maximumMiningMicroseconds = 0;
    checkMpi(MPI_Allreduce(&localResult.miningMicroseconds, &maximumMiningMicroseconds,
        1, MPI_UINT64_T, MPI_MAX, MPI_COMM_WORLD), "MPI_Allreduce(mining time)");

    const bool localEnergyAvailable = localResult.energyJoules.has_value();
    const double localEnergy = localEnergyAvailable ? *localResult.energyJoules : 0.0;
    double totalEnergy = 0.0;
    int availableParticipants = localEnergyAvailable ? 1 : 0;
    int totalAvailableParticipants = 0;
    checkMpi(MPI_Allreduce(&localEnergy, &totalEnergy,
        1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD),"MPI_Allreduce(energy)");
    checkMpi(MPI_Allreduce(&availableParticipants, &totalAvailableParticipants,
        1, MPI_INT, MPI_SUM, MPI_COMM_WORLD),"MPI_Allreduce(energy sensor availability)");

#if defined(__APPLE__)
    const int expectedEnergyParticipants = static_cast<int>(worldSize);
#else
    const int expectedEnergyParticipants = static_cast<int>(topology.hostCount);
#endif

    if (rank != 0) return std::nullopt;
    localResult.miningMicroseconds = maximumMiningMicroseconds;
    localResult.energyJoules = totalAvailableParticipants == expectedEnergyParticipants
        ? std::optional<double>(totalEnergy)
        : std::nullopt;
    return localResult;
}

std::vector<std::string> trialOrder(const std::vector<std::string>& modes, const std::size_t trial) {
    if (modes.size() == 2) {
        const std::size_t positionInCycle = (trial - 1) % 4;
        if (positionInCycle == 1 || positionInCycle == 2) return {modes[1], modes[0]};
        return modes;
    }

    std::vector<std::string> order;
    order.reserve(modes.size());
    const std::size_t offset = (trial - 1) % modes.size();
    for (std::size_t index = 0; index < modes.size(); ++index)
        order.push_back(modes[(offset + index) % modes.size()]);
    return order;
}

std::string displayMode(const std::string_view mode) {
    if (mode == "sequential") return "Sequential";
    if (mode == "threads") return "Threads";
    return "MPI";
}

void printMeasurementsHeader(const std::string_view scenario) {
    std::cout << std::endl << separators::separator_major << "\nMeasurements – "
              << (scenario == "fixed" ? "Fixed" : "Adaptive") << ":\n" << std::flush;
}

void printMeasurement(const MeasurementRecord& record) {
    std::cout << std::setfill('0') << std::setw(2) << record.trial << std::setfill(' ')
        << " | " << std::left << std::setw(12) << (displayMode(record.mode) + ':') << std::right
        << "runtime = " << std::fixed << std::setprecision(3) << std::setw(10)
        << static_cast<double>(record.miningMicroseconds) / 1000.0 << " ms, energy = ";
    if (record.energyJoules)
        std::cout << std::setw(7) << *record.energyJoules << " J";
    else
        std::cout << "[MISSING]";
    std::cout << '\n' << std::flush;
}

void printSummary(const std::string_view scenario,
                  const std::vector<MeasurementRecord>& records,
                  const std::vector<std::string>& modes) {
    std::cout << "Results – " << (scenario == "fixed" ? "Fixed" : "Adaptive") << ":\n";
    std::map<std::string, std::vector<const MeasurementRecord*>> byMode;
    for (const MeasurementRecord& record : records) byMode[record.mode].push_back(&record);

    std::vector<std::uint64_t> sequentialTimes;
    for (const MeasurementRecord* record : byMode.at("sequential"))
        sequentialTimes.push_back(record->miningMicroseconds);
    const TimingStatistics sequentialStats = calculateTimingStatistics(sequentialTimes);
    std::map<std::size_t, double> sequentialEnergyByTrial;
    for (const MeasurementRecord* record : byMode.at("sequential")) {
        if (record->energyJoules)
            sequentialEnergyByTrial.emplace(record->trial, *record->energyJoules);
    }

    for (const std::string& mode : modes) {
        const std::vector<const MeasurementRecord*>& modeRecords = byMode.at(mode);
        std::vector<std::uint64_t> times;
        std::vector<double> energies;
        for (const MeasurementRecord* record : modeRecords) {
            times.push_back(record->miningMicroseconds);
            if (record->energyJoules) energies.push_back(*record->energyJoules);
        }
        const TimingStatistics stats = calculateTimingStatistics(times);
        const double speedup = calculateSpeedup(sequentialStats.meanMicroseconds, stats.meanMicroseconds);
        std::cout << "• " << std::left << std::setw(12) << (displayMode(mode) + ':') << std::right
            << "m = " << times.size() << '/' << modeRecords.size()
            << "; runtime: mean = " << std::fixed << std::setprecision(3) << std::setw(9)
            << stats.meanMicroseconds / 1000.0 << " ms, median = " << std::setw(9)
            << stats.medianMicroseconds / 1000.0 << " ms, speedup = ×"
            << std::setprecision(2) << std::setw(5) << speedup << "; energy: mean = ";

        if (!energies.empty()) {
            const double averageEnergy = std::accumulate(energies.begin(), energies.end(), 0.0) / static_cast<double>(energies.size());
            std::cout << std::setprecision(3) << std::setw(6) << averageEnergy << " J";
        } else {
            std::cout << "[MISSING] (0/" << modeRecords.size() << ')';
        }

        if (mode != "sequential") {
            double pairedSequentialEnergy = 0.0;
            double pairedComparisonEnergy = 0.0;
            std::size_t pairedCount = 0;
            for (const MeasurementRecord* record : modeRecords) {
                const auto baseline = sequentialEnergyByTrial.find(record->trial);
                if (baseline == sequentialEnergyByTrial.end() || !record->energyJoules) continue;
                pairedSequentialEnergy += baseline->second;
                pairedComparisonEnergy += *record->energyJoules;
                ++pairedCount;
            }
            if (pairedCount != 0 && pairedSequentialEnergy > 0) {
                const double change = calculateEnergyChangePercent(pairedSequentialEnergy, pairedComparisonEnergy);
                std::cout << ", consumption ratio = " << std::showpos << std::setprecision(1) << std::setw(5)
                          << change << std::noshowpos << "%";
            } else {
                std::cout << ", consumption ratio = [MISSING]";
            }
        }
        std::cout << '\n';
    }
    std::cout << separators::separator_major << '\n';
}

} // namespace

int main(int argc, char* argv[]) {
    Options options;
    try {
        options = parseOptions(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n' << usage();
        return 2;
    }

    int providedThreadLevel = MPI_THREAD_SINGLE;
    if (MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &providedThreadLevel) != MPI_SUCCESS) {
        std::cerr << "MPI_Init_thread failed\n";
        return 1;
    }

    int rank = 0;
    int worldSizeInteger = 1;
    bool mpiInitialized = true;
    try {
        if (providedThreadLevel < MPI_THREAD_FUNNELED)
            throw std::runtime_error("MPI_THREAD_FUNNELED was not provided");
        checkMpi(MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN), "MPI_Comm_set_errhandler");
        checkMpi(MPI_Comm_rank(MPI_COMM_WORLD, &rank), "MPI_Comm_rank");
        checkMpi(MPI_Comm_size(MPI_COMM_WORLD, &worldSizeInteger), "MPI_Comm_size");
        if (rank < 0 || worldSizeInteger <= 0
            || static_cast<std::uint64_t>(worldSizeInteger) > std::numeric_limits<MpiWorldSize>::max())
            throw std::runtime_error("MPI returned an invalid rank or world size");

        if (options.help) {
            if (rank == 0) std::cout << usage();
            checkMpi(MPI_Finalize(), "MPI_Finalize");
            return 0;
        }

        const MpiRank mpiRank = rank;
        const MpiWorldSize worldSize = worldSizeInteger;
        const HostTopology topology = determineHostTopology(rank, worldSizeInteger);
        EnergyMonitor energyMonitor;

        std::vector<std::string> comparisonModes;
        if (options.mode == "threads" || options.mode == "both") comparisonModes.emplace_back("threads");
        if (options.mode == "mpi"     || options.mode == "both") comparisonModes.emplace_back("mpi");
        std::vector<std::string> modes{"sequential"};
        modes.insert(modes.end(), comparisonModes.begin(), comparisonModes.end());

#if defined(__APPLE__)
        const std::size_t mpiEnergyParticipants = worldSizeInteger;
#else
        const std::size_t mpiEnergyParticipants = topology.hostCount;
#endif
        const std::size_t localEnergyParticipants = options.noEnergy ? 0 : 1;
        const std::size_t configuredEnergyParticipants = options.noEnergy ? 0
            : options.mode == "threads" ? localEnergyParticipants : mpiEnergyParticipants;
        MeasurementCacheConfig cacheConfig;
        cacheConfig.mode = options.mode;
        cacheConfig.repetitions = options.repetitions;
        cacheConfig.mpiRanks = static_cast<std::size_t>(worldSizeInteger);
        cacheConfig.workers = options.workers;
        cacheConfig.energyParticipants = configuredEnergyParticipants;
        cacheConfig.energySource = options.noEnergy ? "disabled" : energy_backend_name();
        cacheConfig.fixedDifficulty = options.difficulty;
        cacheConfig.fixedBlocks = 1;
        cacheConfig.adaptiveInitialDifficulty = options.adaptiveDifficulty;
        cacheConfig.adaptiveBlocks = options.adaptiveBlocks;
        const std::string cachePath = options.csvPath.value_or(measurementCacheFilename(cacheConfig));

        std::vector<MeasurementRecord> allRecords;
        int cacheHit = 0;
        if (rank == 0 && options.cached) {
            std::ifstream cacheInput(cachePath);
            if (cacheInput) {
                std::string cacheError;
                std::optional<std::vector<MeasurementRecord>> cachedRecords =
                    readMeasurementCache(cacheInput, cacheConfig, modes, cacheError);
                if (cachedRecords) {
                    allRecords = std::move(*cachedRecords);
                    cacheHit = 1;
                    std::cout << "[INFO] Using cached measurements from " << cachePath << '\n';
                } else {
                    std::cout << "[INFO] No complete cache found for this configuration (" << cacheError
                        << "); running measurements.\n";
                }
            } else {
                std::cout << "[INFO] No cache found for this configuration, running measurements.\n";
            }
        }
        checkMpi(MPI_Bcast(&cacheHit, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(cache status)");

        if (rank == 0) {
            std::cout << separators::separator_major << "\nMeasurements – Input Parameters\n"
                << separators::separator_minor << '\n'
                << "• Energy source: " << cacheConfig.energySource << '\n'
                << "• Energy sampling participants: ";
            if (options.mode == "both") {
                std::cout << localEnergyParticipants << " (sequential/threads), "
                          << (options.noEnergy ? 0 : mpiEnergyParticipants) << " (MPI)\n";
            } else if (options.mode == "mpi") {
                std::cout << localEnergyParticipants << " (sequential), "
                          << (options.noEnergy ? 0 : mpiEnergyParticipants) << " (MPI)\n";
            } else {
                std::cout << localEnergyParticipants << '\n';
            }
            std::cout << "• MPI ranks: " << worldSizeInteger << '\n'
                      << "• Strategy comparison: ";
            for (std::size_t index = 0; index < comparisonModes.size(); ++index) {
                if (index != 0) std::cout << ", ";
                std::cout << displayMode(comparisonModes[index]);
            }
            std::cout << '\n'
                << "• Workers per threaded/MPI miner: " << options.workers << '\n'
                << "• Trials per scenario per mode: " << options.repetitions << '\n'
                << "• Measurement parameters:\n"
                << "  › Fixed: difficulty = " << static_cast<unsigned int>(options.difficulty)
                << ", blocks = 1\n"
                << "  › Adaptive: initial difficulty = " << static_cast<unsigned int>(options.adaptiveDifficulty)
                << ", blocks = " << options.adaptiveBlocks
                << " (retargeted every 10 blocks; block 11 uses the adjusted difficulty)\n"
                << "• Cache CSV: " << cachePath << '\n'
                << separators::separator_major << '\n';
        }

        std::ofstream cacheOutput;
        int cacheReady = 1;
        std::string cacheOpenError;
        if (rank == 0 && !cacheHit) {
            try {
                const std::filesystem::path cacheFilePath(cachePath);
                if (!cacheFilePath.parent_path().empty())
                    std::filesystem::create_directories(cacheFilePath.parent_path());
                cacheOutput.open(cacheFilePath, std::ios::out | std::ios::trunc);
                if (!cacheOutput) throw std::runtime_error("could not open cache CSV for writing");
                writeMeasurementCacheHeader(cacheOutput);
                if (!cacheOutput) throw std::runtime_error("could not write cache CSV header");
            } catch (const std::exception& error) {
                cacheReady = 0;
                cacheOpenError = error.what();
            }
        }
        checkMpi(MPI_Bcast(&cacheReady, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(cache output status)");
        if (!cacheReady) {
            broadcastError(cacheOpenError, rank);
            throw std::runtime_error(cacheOpenError);
        }

        struct Scenario {
            std::string_view name;
            std::uint8_t difficulty;
            std::size_t blocks;
        };
        const std::array scenarios{
            Scenario{"fixed", options.difficulty, 1},
            Scenario{"adaptive", options.adaptiveDifficulty, options.adaptiveBlocks}
        };

        for (const Scenario& scenario : scenarios) {
            std::vector<MeasurementRecord> scenarioRecords;
            if (rank == 0) printMeasurementsHeader(scenario.name);
            if (cacheHit) {
                for (const MeasurementRecord& record : allRecords) {
                    if (record.scenario != scenario.name) continue;
                    scenarioRecords.push_back(record);
                    if (rank == 0) printMeasurement(record);
                }
            } else {
                for (std::size_t trial = 1; trial <= options.repetitions; ++trial) {
                    const std::vector<std::string> order = trialOrder(modes, trial);
                    for (std::size_t index = 0; index < order.size(); ++index) {
                        const std::string& mode = order[index];
                        const std::optional<RunResult> result = measureMode(
                            mode, scenario.difficulty, scenario.blocks, options.workers, rank,
                            mpiRank, worldSize, topology, options.noEnergy, energyMonitor);
                        if (rank != 0) continue;
                        if (!result) throw std::runtime_error("Rank 0 did not receive a measurement result");
                        MeasurementRecord record;
                        record.scenario = scenario.name;
                        record.trial = trial;
                        record.mode = mode;
                        record.orderPosition = index + 1;
                        record.energyParticipants = mode == "mpi"
                            ? (options.noEnergy ? 0 : mpiEnergyParticipants) : localEnergyParticipants;
                        record.miningMicroseconds = result->miningMicroseconds;
                        record.energyJoules = result->energyJoules;
                        record.difficulties = result->difficulties;
                        scenarioRecords.push_back(record);
                        allRecords.push_back(record);
                        writeMeasurementCacheRecord(cacheOutput, cacheConfig, record);
                        if (!cacheOutput) throw std::runtime_error("Failed while writing measurement cache CSV");
                        printMeasurement(record);
                    }
                }
            }
            if (rank == 0) {
                std::cout << separators::separator_minor << '\n';
                printSummary(scenario.name, scenarioRecords, modes);
            }
        }

        if (rank == 0) {
            if (cacheHit) std::cout << "[INFO] Reused cached results; no mining was performed.\n";
            else std::cout << "[INFO] Measurement cache written to " << cachePath << '\n';
        }
        checkMpi(MPI_Finalize(), "MPI_Finalize");
        mpiInitialized = false;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[MPI rank " << rank << "] " << error.what() << '\n';
        if (mpiInitialized) MPI_Abort(MPI_COMM_WORLD, 1);
        return 1;
    }
}