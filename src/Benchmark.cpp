#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <mpi.h>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include "ActiveEnergyReduction.hpp"
#include "Blockchain.hpp"
#include "EnergyMonitor.hpp"
#include "MeasurementCache.hpp"
#include "MeasurementSchedule.hpp"
#include "MeasurementStats.hpp"
#include "MinerFactory.hpp"
#include "Separators.hpp"
#include "SharedStopSignal.hpp"

namespace {

struct Options {
    bool noEnergy = false;
    bool recompute = false;
    bool pilotOnly = false;
    bool lowLoad = false;
    bool help = false;
    std::string sharedStopName;
};

struct RunResult {
    std::uint64_t miningMicroseconds = 0;
    std::optional<double> energyJoules;
    std::vector<std::uint8_t> difficulties;
    std::vector<std::uint64_t> blockDurationsMicroseconds;
};

std::string usage() {
    return
        "Usage: loopchain-benchmark [options]\n"
        "  --pilot                     Run only an unrecorded fixed-workload pilot, then exit\n"
        "  --low-load                  With --pilot, use difficulty 3, 1 block, 1 worker per active rank\n"
        "  --no-energy                 Skip OS energy sampling\n"
        "  --recompute                 Discard matching staging data and start a fresh run\n"
        "  --help                      Show this help\n\n"
        "Runs Sequential, Threads, and MPI-1/2/4/6 with 12 total mining workers, 25 trials,\n"
        "fixed difficulty 5/5 blocks, and adaptive difficulty 5/11 blocks; no pilot is run by default.\n";
}

Options parseOptions(const int argc, char* argv[]) {
    Options options;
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
        if (option == "--pilot") {
            options.pilotOnly = true;
            continue;
        }
        if (option == "--low-load") {
            options.lowLoad = true;
            continue;
        }
        if (option == "--recompute") {
            options.recompute = true;
            continue;
        }
        if (option == "--loopchain-stop-shm") {
            if (i + 1 >= argc || argv[i + 1][0] == '\0')
                throw std::invalid_argument("--loopchain-stop-shm requires a name");
            options.sharedStopName = argv[++i];
            continue;
        }
        throw std::invalid_argument("Unknown option: " + std::string(option));
    }
    if (options.lowLoad && !options.pilotOnly)
        throw std::invalid_argument("--low-load requires --pilot");
    return options;
}

void checkMpi(const int status, const char* operation) {
    if (status != MPI_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed");
}

void broadcastRootMessage(std::string& message, const int rank) {
    int length = rank == 0 ? static_cast<int>(message.size()) : 0;
    checkMpi(MPI_Bcast(&length, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(message length)");
    std::vector<char> buffer(static_cast<std::size_t>(length) + 1, '\0');
    if (rank == 0) std::ranges::copy(message.begin(), message.end(), buffer.begin());
    checkMpi(MPI_Bcast(buffer.data(), length + 1, MPI_CHAR, 0, MPI_COMM_WORLD), "MPI_Bcast(message)");
    message.assign(buffer.data(), static_cast<std::size_t>(length));
}

std::unique_ptr<SharedStopSignal> openSharedStopSignal(const std::string& name, const int rank) {
    std::unique_ptr<SharedStopSignal> signal;
    int created = 1;
    std::string error;
    if (rank == 0) {
        try {
            signal = SharedStopSignal::create(name);
        } catch (const std::exception& exception) {
            created = 0;
            error = exception.what();
        }
    }
    checkMpi(MPI_Bcast(&created, 1, MPI_INT, 0, MPI_COMM_WORLD),
             "MPI_Bcast(shared stop signal creation status)");
    if (!created) {
        broadcastRootMessage(error, rank);
        throw std::runtime_error("Could not create shared stop signal: " + error);
    }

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
             "MPI_Allreduce(shared stop signal open status)");
    if (anyOpenFailure) {
        if (rank == 0) SharedStopSignal::unlinkName(name);
        throw std::runtime_error("An MPI rank could not open the shared stop signal");
    }
    if (rank == 0) SharedStopSignal::unlinkName(name);
    return signal;
}

std::string displayMode(const std::string_view mode) {
    if (mode == "sequential") return "Sequential";
    if (mode == "threads") return "Threads";
    if (mode == "mpi") return "MPI";
    if (mode == "mpi-1") return "MPI-1";
    if (mode == "mpi-2") return "MPI-2";
    if (mode == "mpi-4") return "MPI-4";
    if (mode == "mpi-6") return "MPI-6";
    return std::string(mode);
}

void printMeasurementsHeader(const std::string_view scenario) {
    std::cout << std::endl << separators::separator_major << "\nMeasurements – "
        << (scenario == "fixed" ? "Fixed" : "Adaptive") << ":\n" << std::flush;
}

std::string formatMeasurementLabel(const MeasurementRecord& record) {
    std::ostringstream line;
    line << std::setfill('0') << std::setw(2) << record.trial << std::setfill(' ')
        << " | " << std::left << std::setw(12) << (displayMode(record.strategy) + ':') << std::right;
    return line.str();
}

std::string formatMeasurement(const MeasurementRecord& record) {
    std::ostringstream line;
    line << "runtime = " << std::fixed << std::setprecision(3) << std::setw(record.scenario == "fixed" ? 8 : 10)
        << static_cast<double>(record.miningMicroseconds) / 1000.0 << " ms, "
        << "energy = ";
    if (record.energyJoules)
        line << std::setw(record.scenario == "fixed" ? 6 : 7) << *record.energyJoules << " J";
    else
        line << "[MISSING]";
    return line.str();
}

void printMeasurementLabel(const MeasurementRecord& record) {
    std::cout << formatMeasurementLabel(record) << std::flush;
}

void printMeasurement(const MeasurementRecord& record) {
    std::cout << formatMeasurement(record) << '\n' << std::flush;
}

void printCachedMeasurement(const MeasurementRecord& record) {
    std::cout << formatMeasurementLabel(record) << formatMeasurement(record) << '\n' << std::flush;
}

} // namespace

namespace {

struct WorkloadScenario {
    std::string_view name;
    std::uint8_t initialDifficulty;
    std::size_t blocks;
};

std::vector<TrialMeasurement> measurementsForMode(const std::vector<MeasurementRecord>& records,
                                                   const std::string_view mode) {
    std::vector<TrialMeasurement> measurements;
    for (const MeasurementRecord& record : records) {
        if (record.strategy == mode)
            measurements.push_back({record.trial, record.miningMicroseconds, record.energyJoules});
    }
    return measurements;
}

const MeasurementRecord* findMeasurementRecord(const std::vector<MeasurementRecord>& records,
                                               const std::string_view scenario,
                                               const std::size_t trial,
                                               const std::string_view strategy,
                                               const std::size_t mpiRanks) {
    const auto found = std::ranges::find_if(records.begin(), records.end(), [&](const MeasurementRecord& record) {
        return record.scenario == scenario && record.trial == trial && record.strategy == strategy
            && record.mpiRanks == mpiRanks;
    });
    return found == records.end() ? nullptr : &*found;
}

std::string percentage(const double value, const std::uint8_t width) {
    std::ostringstream output;
    output << std::showpos << std::fixed << std::setprecision(1) << std::setw(width) << value << std::noshowpos << '%';
    return output.str();
}

void printPairedDetails(const std::string_view label,
                        const std::vector<TrialMeasurement>& baseline,
                        const std::vector<TrialMeasurement>& comparison) {
    const PairedComparisonStatistics paired = calculatePairedComparison(baseline, comparison);
    std::cout << "• " << label << ": median paired speedup = ×" << std::fixed << std::setprecision(2)
        << paired.speedup.median << " (faster = " << paired.fasterCount << '/'
        << paired.runtimePairCount << "), median consumption ratio = " << std::flush;
    if (paired.energyChange)
        std::cout << percentage(paired.energyChange->median, 5) << " (lower energy = "
            << paired.lowerEnergyCount << '/' << paired.energyPairCount << ")\n" << std::flush;
    else
        std::cout << "[MISSING] (paired energy = 0/" << measurementTrialCount << ")\n" << std::flush;

    for (const PairedTrialRatios& ratio : paired.trials) {
        std::cout << "  › Trial " << std::setfill('0') << std::setw(2) << ratio.trialId << std::setfill(' ')
            << ": speedup = ×" << std::fixed << std::setprecision(2) << std::setw(5) << ratio.speedup
            << ", consumption ratio = " << std::flush;
        if (ratio.energyChangePercent) std::cout << percentage(*ratio.energyChangePercent, 6) << std::flush;
        else std::cout << "[MISSING]" << std::flush;
        std::cout << std::endl << std::flush;
    }
}

void printRobustSummary(const std::string_view scenario,
                        const std::vector<MeasurementRecord>& records,
                        const std::vector<std::string>& modes) {
    std::cout << "Results – " << (scenario == "fixed" ? "Fixed" : "Adaptive") << ":\n" << std::flush;
    std::cout << "\nPer-Mode:\n" << std::flush;
    std::map<std::string, std::vector<TrialMeasurement>> byMode;
    for (const std::string& mode : modes) byMode.emplace(mode, measurementsForMode(records, mode));
    const auto& sequential = byMode.at("sequential");

    for (const std::string& mode : modes) {
        const auto& measurements = byMode.at(mode);
        if (measurements.empty()) throw std::runtime_error("A configuration has no valid runtime trials");
        std::vector<double> runtimes;
        std::vector<double> energies;
        for (const TrialMeasurement& measurement : measurements) {
            runtimes.push_back(static_cast<double>(measurement.runtimeMicroseconds) / 1000.0);
            if (measurement.energyJoules) energies.push_back(*measurement.energyJoules);
        }
        const DistributionStatistics runtimeStats = calculateDistributionStatistics(runtimes);
        std::cout << "• " << std::left << std::setw(12) << (displayMode(mode) + ':') << std::right
            << "trials = " << measurements.size() << '/' << measurementTrialCount
            << "; runtime: median = " << std::fixed << std::setprecision(3) << std::setw(scenario == "fixed" ? 8 : 9)
            << runtimeStats.median << " ms, IQR = [" << std::setw(scenario == "fixed" ? 8 : 9) << runtimeStats.firstQuartile
            << ", " << std::setw(scenario == "fixed" ? 8 : 9) << runtimeStats.thirdQuartile << "] ms" << std::flush;

        std::optional<PairedComparisonStatistics> paired;
        if (mode != "sequential") {
            paired = calculatePairedComparison(sequential, measurements);
            std::cout << " (faster = " << paired->fasterCount << '/' << paired->runtimePairCount << ')' << std::flush;
        }

        if (mode == "sequential")
            std::cout << ';' << std::string(18, ' ') << "energy: " << std::flush;
        else std::cout << "; energy: " << std::flush;
        if (const std::optional<DistributionStatistics> energyStats = calculateAvailableStatistics(energies)) {
            std::cout << "median = " << std::fixed << std::setprecision(3) << std::setw(6)
                << energyStats->median << " J, IQR = [" << std::setw(6)
                << energyStats->firstQuartile << ", " << std::setw(6)
                << energyStats->thirdQuartile << "] J "
                << "(readings " << energies.size() << '/' << measurementTrialCount << std::flush;
        } else std::cout << "[MISSING] (readings 0/" << measurementTrialCount << std::flush;

        if (mode == "sequential") std::cout << ')' << std::flush;
        else if (paired) {
            if (paired->energyPairCount != 0)
                std::cout << ", lower energy = " << paired->lowerEnergyCount << '/'
                    << paired->energyPairCount << ')' << std::flush;
            else
                std::cout << ", lower energy = [MISSING] (0/" << measurementTrialCount << ") )" << std::flush;
        }
        std::cout << '\n' << std::flush;
    }

    std::cout << "\nPer-Trial:\n" << std::flush;
    for (const std::string& mode : modes) {
        if (mode == "sequential") continue;
        printPairedDetails(displayMode(mode) + " / Sequential", sequential, byMode.at(mode));
    }
    printPairedDetails("MPI-6 / MPI-1", byMode.at("mpi-1"), byMode.at("mpi-6"));
    std::cout << separators::separator_major << std::endl << std::flush;
}

MeasurementStrategy strategyFromCode(const int code) {
    if (code < 0 || static_cast<std::size_t>(code) >= measurementBaseOrder.size())
        throw std::runtime_error("Received an invalid measurement configuration");
    return measurementBaseOrder[static_cast<std::size_t>(code)];
}

bool isMpiStrategy(const MeasurementStrategy strategy) {
    return strategy == MeasurementStrategy::Mpi1 || strategy == MeasurementStrategy::Mpi2
        || strategy == MeasurementStrategy::Mpi4 || strategy == MeasurementStrategy::Mpi6;
}

RunResult runConfiguredStrategy(const MeasurementStrategy scheduledStrategy,
                                const WorkloadScenario& scenario,
                                const std::size_t trial,
                                const std::size_t orderPosition,
                                const int rank,
                                const int worldSize,
                                const bool noEnergy,
                                EnergyMonitor& energyMonitor,
                                SharedStopSignal* sharedStopSignal,
                                const bool lowLoad = false) {
    const bool mpi = isMpiStrategy(scheduledStrategy);
    const bool sampleEnergy = !noEnergy
        && (!mpi || energy_backend_scope() == EnergyBackendScope::Process);
    const std::size_t activeRanks = mpi ? mpiRanksFor(scheduledStrategy) : 1;
    const std::size_t workersPerRank = lowLoad ? 1 : workersPerRankFor(scheduledStrategy);
    std::unique_ptr<Blockchain> chain;
    if (rank == 0) chain = std::make_unique<Blockchain>(scenario.initialDifficulty);

    RunResult run;
    double accumulatedEnergyJoules = 0.0;
    bool everyEnergyWindowAvailable = sampleEnergy;

    for (std::size_t blockIndex = 0; blockIndex < scenario.blocks; ++blockIndex) {
        if (rank == 0 && sharedStopSignal) sharedStopSignal->reset();
        int configuration[4]{static_cast<int>(scheduledStrategy), static_cast<int>(activeRanks),
                             static_cast<int>(workersPerRank), static_cast<int>(scenario.blocks)};
        checkMpi(MPI_Bcast(configuration, 4, MPI_INT, 0, MPI_COMM_WORLD),
                 "MPI_Bcast(measurement configuration)");
        const MeasurementStrategy strategy = strategyFromCode(configuration[0]);
        if (strategy != scheduledStrategy || configuration[1] != static_cast<int>(activeRanks)
            || configuration[2] != static_cast<int>(workersPerRank)
            || configuration[3] != static_cast<int>(scenario.blocks))
            throw std::runtime_error("Measurement configuration differs across MPI ranks");

        MPI_Comm subgroup = MPI_COMM_NULL;
        int subgroupRank = -1;
        int subgroupSize = 0;
        const bool active = static_cast<std::size_t>(rank) < activeRanks;
        if (mpi) {
            const int color = active ? 0 : MPI_UNDEFINED;
            checkMpi(MPI_Comm_split(MPI_COMM_WORLD, color, rank, &subgroup),
                     "MPI_Comm_split(measurement subgroup)");
            if (active) {
                checkMpi(MPI_Comm_rank(subgroup, &subgroupRank), "MPI_Comm_rank(measurement subgroup)");
                checkMpi(MPI_Comm_size(subgroup, &subgroupSize), "MPI_Comm_size(measurement subgroup)");
                if (subgroupRank != rank || subgroupSize != static_cast<int>(activeRanks))
                    throw std::runtime_error("MPI subgroup membership is not the first ranks in world order");
            }
        }

        Block candidate;
        if (rank == 0) {
            const auto timestamp = static_cast<std::int64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
            candidate = chain->createCandidate("Measurement " + std::to_string(blockIndex + 1), timestamp);
        }

        std::unique_ptr<PreparedMining> session;
        if (active) {
            std::unique_ptr<Miner> miner;
            if (mpi) {
                MPI_Comm completionCommunicator = activeRanks == static_cast<std::size_t>(worldSize)
                    ? MPI_COMM_WORLD : subgroup;
                miner = MinerFactory::create(MpiMiningSettings{workersPerRank}, subgroup,
                    completionCommunicator, static_cast<MpiRank>(subgroupRank),
                    static_cast<MpiWorldSize>(subgroupSize), sharedStopSignal);
            } else if (strategy == MeasurementStrategy::Threads) {
                miner = MinerFactory::create(ThreadedMiningSettings{workersPerRank});
            } else {
                miner = MinerFactory::create(SequentialMiningSettings{});
            }
            session = miner->prepareMining(candidate);
        }

        checkMpi(MPI_Barrier(MPI_COMM_WORLD), "MPI_Barrier(start alignment)");
        if (sampleEnergy && (mpi ? active : rank == 0))
            energyMonitor.begin_window("mining-block");
        if (mpi && active)
            checkMpi(MPI_Barrier(subgroup), "MPI_Barrier(energy baseline alignment)");

        std::chrono::steady_clock::time_point wallStart;
        double mpiStart = 0.0;
        if (rank == 0) {
            if (mpi) mpiStart = MPI_Wtime();
            else wallStart = std::chrono::steady_clock::now();
        }

        MiningResult localResult;
        if (active) {
            if (mpi) {
                if (subgroupRank == 0) session->start();
                if (activeRanks > 1) {
                    int releaseWorkers = 1;
                    checkMpi(MPI_Bcast(&releaseWorkers, 1, MPI_INT, 0, subgroup),
                             "MPI_Bcast(start worker pools)");
                    if (subgroupRank != 0) session->start();
                }
            } else {
                session->start();
            }
            localResult = session->joinWorkers();
            if (mpi) session->synchronize();
        } else {
            int releaseValue = 0;
            const int releaseTag = 1400 + rank;
            checkMpi(MPI_Recv(&releaseValue, 1, MPI_INT, 0, releaseTag, MPI_COMM_WORLD, MPI_STATUS_IGNORE),
                     "MPI_Recv(RELEASE)");
            if (releaseValue != static_cast<int>(scheduledStrategy))
                throw std::runtime_error("Received a RELEASE for the wrong measurement configuration");
        }

        if (rank == 0) {
            std::uint64_t blockElapsed = 0;
            if (mpi) {
                const double elapsedSeconds = MPI_Wtime() - mpiStart;
                blockElapsed = static_cast<std::uint64_t>(elapsedSeconds * 1'000'000.0);
            } else {
                blockElapsed = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - wallStart).count());
            }
            run.miningMicroseconds += blockElapsed;
            run.blockDurationsMicroseconds.push_back(blockElapsed);
        }

        std::optional<double> localEnergyJoules;
        if (sampleEnergy && (mpi ? active : rank == 0)) {
            const EnergyMetrics metrics = energyMonitor.end_window("mining-block");
            if (metrics.energy_mj) localEnergyJoules = *metrics.energy_mj / 1000.0;
        }
        if (mpi && sampleEnergy && active) {
            const ActiveEnergyTotal totalEnergy = sumActiveRankEnergy(localEnergyJoules, subgroup);
            if (rank == 0) {
                if (totalEnergy.available) accumulatedEnergyJoules += totalEnergy.joules;
                else everyEnergyWindowAvailable = false;
            }
        } else if (!mpi && sampleEnergy && rank == 0) {
            if (localEnergyJoules) accumulatedEnergyJoules += *localEnergyJoules;
            else everyEnergyWindowAvailable = false;
        }

        if (active) {
            const MiningResult result = session->selectProof(std::move(localResult));
            if (rank == 0) {
                if (!chain->appendBlock(result.block))
                    throw std::runtime_error("Mined block was rejected by the blockchain");
                run.difficulties.push_back(result.block.difficulty);
            }
            if (mpi) checkMpi(MPI_Comm_free(&subgroup), "MPI_Comm_free(measurement subgroup)");
        }

        if (activeRanks < static_cast<std::size_t>(worldSize)) {
            if (rank == 0) {
                for (std::size_t idleRank = activeRanks; idleRank < static_cast<std::size_t>(worldSize); ++idleRank) {
                    const int releaseValue = static_cast<int>(scheduledStrategy);
                    checkMpi(MPI_Send(&releaseValue, 1, MPI_INT, static_cast<int>(idleRank),
                                      1400 + static_cast<int>(idleRank), MPI_COMM_WORLD),
                             "MPI_Send(RELEASE)");
                }
            }
            checkMpi(MPI_Barrier(MPI_COMM_WORLD), "MPI_Barrier(after RELEASE)");
        }
    }

    if (rank == 0) {
        if (!chain->validateChain()) throw std::runtime_error("Mined blockchain failed validation");
        if (everyEnergyWindowAvailable) run.energyJoules = accumulatedEnergyJoules;
    }
    (void)trial;
    (void)orderPosition;
    return run;
}

} // namespace

int runBenchmark(int argc, char* argv[]) {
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
    int worldSize = 1;
    try {
        if (providedThreadLevel < MPI_THREAD_FUNNELED)
            throw std::runtime_error("MPI_THREAD_FUNNELED was not provided");
        checkMpi(MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN), "MPI_Comm_set_errhandler");
        checkMpi(MPI_Comm_rank(MPI_COMM_WORLD, &rank), "MPI_Comm_rank");
        checkMpi(MPI_Comm_size(MPI_COMM_WORLD, &worldSize), "MPI_Comm_size");
        if (options.help) {
            if (rank == 0) std::cout << usage() << std::flush;
            checkMpi(MPI_Finalize(), "MPI_Finalize");
            return 0;
        }
        if (worldSize != 6)
            throw std::invalid_argument("The paired benchmark must be launched with exactly six MPI ranks");
        if (options.sharedStopName.empty())
            throw std::invalid_argument("Benchmark workers require a shared stop signal name");
        MPI_Comm sharedMemoryGroup = MPI_COMM_NULL;
        checkMpi(MPI_Comm_split_type(MPI_COMM_WORLD, MPI_COMM_TYPE_SHARED, rank, MPI_INFO_NULL,
                                     &sharedMemoryGroup),
                 "MPI_Comm_split_type(shared-memory group)");
        int sharedMemoryRanks = 0;
        checkMpi(MPI_Comm_size(sharedMemoryGroup, &sharedMemoryRanks),
                 "MPI_Comm_size(shared-memory group)");
        checkMpi(MPI_Comm_free(&sharedMemoryGroup), "MPI_Comm_free(shared-memory group)");
        if (sharedMemoryRanks != worldSize)
            throw std::invalid_argument("All benchmark MPI ranks must run on one shared-memory host");
        std::unique_ptr<SharedStopSignal> sharedStopSignal =
            openSharedStopSignal(options.sharedStopName, rank);

        EnergyMonitor energyMonitor;
        const std::vector<std::string> modes{
            "sequential", "threads", "mpi-1", "mpi-2", "mpi-4", "mpi-6"
        };
        constexpr std::uint8_t fixedDifficulty = 5;
        constexpr std::uint8_t adaptiveInitialDifficulty = 5;
        MeasurementCacheConfig cacheConfig;
        cacheConfig.trialCount = measurementTrialCount;
        cacheConfig.totalWorkers = totalMiningWorkers;
        cacheConfig.mpiRanks = {1, 2, 4, 6};
        cacheConfig.baseOrder = modes;
        cacheConfig.workerPolicy = "12_total_threads_or_evenly_divided_across_active_mpi_ranks";
        cacheConfig.timingSemantics =
            "rank0_clock_after_world_barrier;mpi1_local_workers_no_shared_stop_no_start_bcast_or_completion_barrier;"
            "multi_rank_start_bcast_and_completion_barrier";
        cacheConfig.completionSemantics =
            "first_proof_sets_shared_stop_then_active_ranks_join_sync_and_select_first_proof";
        cacheConfig.energyParticipants = {
            {"sequential", options.noEnergy ? 0U : 1U},
            {"threads", options.noEnergy ? 0U : 1U},
            {"mpi-1", options.noEnergy ? 0U : 1U},
            {"mpi-2", options.noEnergy ? 0U : 2U},
            {"mpi-4", options.noEnergy ? 0U : 4U},
            {"mpi-6", options.noEnergy ? 0U : 6U}
        };
        cacheConfig.energySource = options.noEnergy ? "disabled" : energy_backend_name();
        cacheConfig.fixedDifficulty = fixedDifficulty;
        cacheConfig.fixedBlocks = 5;
        cacheConfig.adaptiveInitialDifficulty = adaptiveInitialDifficulty;
        cacheConfig.adaptiveBlocks = 11;
        cacheConfig.adaptiveRetargetEvery = Blockchain::difficultyAdjustmentInterval;
        const std::filesystem::path cacheDirectory(LOOPCHAIN_MEASUREMENTS_CACHE_DIR);
        std::string cachePath = (cacheDirectory / measurementCacheFilename(cacheConfig)).string();
        std::string stagingPath = (cacheDirectory / measurementCacheStagingFilename(cacheConfig)).string();

        std::vector<MeasurementRecord> allRecords;
        const auto inspectCache = [&] {
            int status = 0;
            int failed = 0;
            std::string error;
            if (rank == 0 && !options.recompute) {
                try {
                    if (std::filesystem::exists(stagingPath)) {
                        if (!repairMeasurementCacheStageTail(stagingPath, error))
                            throw std::runtime_error(error);
                        std::ifstream input(stagingPath);
                        const auto cache = readMeasurementCache(input, cacheConfig, stagingPath, error);
                        if (!cache) throw std::runtime_error(error);
                        allRecords = cache->records;
                        if (cache->state == MeasurementCacheState::Complete) {
                            if (!commitMeasurementCacheStage(stagingPath, cachePath, error))
                                throw std::runtime_error(error);
                            status = 2;
                        } else {
                            status = cache->state == MeasurementCacheState::Partial ? 1 : 3;
                        }
                    } else if (std::filesystem::exists(cachePath)) {
                        std::ifstream input(cachePath);
                        const auto cache = readMeasurementCache(input, cacheConfig, cachePath, error);
                        if (!cache) throw std::runtime_error(error);
                        if (cache->state != MeasurementCacheState::Complete)
                            throw std::runtime_error("final cache is not complete");
                        allRecords = cache->records;
                        status = 2;
                    }
                } catch (const std::exception& exception) {
                    failed = 1;
                    error = exception.what();
                    std::cerr << "[ERROR] Cache rejected: " << error
                              << ". Use --recompute to start a new staging run.\n";
                }
            }
            checkMpi(MPI_Bcast(&failed, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(cache validation status)");
            if (failed) {
                broadcastRootMessage(error, rank);
                throw std::runtime_error("Cache validation failed: " + error);
            }
            checkMpi(MPI_Bcast(&status, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(cache state)");
            return status;
        };

        int cacheStatus = options.pilotOnly || options.recompute ? 0 : inspectCache();

        if (options.pilotOnly) {
            const auto runPilotSet = [&](const std::uint8_t difficulty) {
                const WorkloadScenario pilot{"fixed",
                                             static_cast<std::uint8_t>(options.lowLoad ? 3 : difficulty),
                                             options.lowLoad ? 1U : 5U};
                std::vector<RunResult> results(measurementBaseOrder.size());
                if (rank == 0) {
                    if (options.lowLoad)
                        std::cout << separators::separator_major
                            << "\nLOW-LOAD SMOKE PILOT (not measurement-comparable): difficulty 3, "
                            << "1 block, 1 worker per active rank\n" << std::flush;
                    else
                        std::cout << separators::separator_major
                                  << "\nUnrecorded fixed-workload pilot (difficulty "
                                  << static_cast<unsigned int>(difficulty) << ")\n" << std::flush;
                    std::cout << "MPI energy is the sum of active-rank process energies; comparable to Sequential/Threads\n" << std::flush;
                }
                for (std::size_t index = 0; index < measurementBaseOrder.size(); ++index) {
                    const std::string pilotLabel = (options.lowLoad ? "[SMOKE] " : "[PILOT] ")
                        + displayMode(measurementStrategyName(measurementBaseOrder[index])) + ':';
                    if (rank == 0)
                        std::cout << pilotLabel << std::flush;
                    results[index] = runConfiguredStrategy(measurementBaseOrder[index], pilot, 0, index + 1,
                        rank, worldSize, options.noEnergy, energyMonitor, sharedStopSignal.get(), options.lowLoad);
                    if (rank != 0) continue;
                    std::ostringstream resultLine;
                    resultLine << " runtime = " << std::fixed << std::setprecision(3)
                        << static_cast<double>(results[index].miningMicroseconds) / 1000.0 << " ms; blocks = [";
                    for (std::size_t block = 0; block < results[index].blockDurationsMicroseconds.size(); ++block) {
                        if (block != 0) resultLine << ", ";
                        resultLine << static_cast<double>(results[index].blockDurationsMicroseconds[block]) / 1000.0;
                    }
                    resultLine << "] ms; energy = ";
                    if (results[index].energyJoules) resultLine << *results[index].energyJoules << " J";
                    else resultLine << "[MISSING]";
                    std::cout << resultLine.str() << '\n' << std::flush;
                }

            };

            runPilotSet(fixedDifficulty);
        }

        if (options.pilotOnly) {
            if (rank == 0)
                std::cout << (options.lowLoad
                    ? "[INFO] Low-load smoke test complete; no campaign or cache processing was performed.\n"
                    : "[INFO] Pilot-only run complete; no campaign or cache processing was performed.\n") << std::flush;
            checkMpi(MPI_Finalize(), "MPI_Finalize");
            return 0;
        }

        if (options.recompute) {
            int failed = 0;
            std::string error;
            if (rank == 0 && !removeMeasurementCacheStage(stagingPath, error)) {
                failed = 1;
                std::cerr << "[ERROR] " << error << '\n';
            }
            checkMpi(MPI_Bcast(&failed, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(recompute status)");
            if (failed) {
                broadcastRootMessage(error, rank);
                throw std::runtime_error(error);
            }
            allRecords.clear();
            cacheStatus = 0;
        }

        if (rank == 0) {
            std::cout << separators::separator_major << '\n' << std::flush;
            if (options.recompute)
                std::cout << "[INFO] --recompute removed only the matching staging file; the final cache is preserved.\n" << std::flush;
            else if (cacheStatus == 0)
                std::cout << "[INFO] No compatible cache found for this configuration, running measurements.\n" << std::flush;
            else if (cacheStatus == 1)
                std::cout << "[INFO] Resuming partial staging cache '" << stagingPath << "' ("
                          << allRecords.size() << "/" << measurementTrialCount * modes.size() * 2
                          << " records present).\n" << std::flush;
            else if (cacheStatus == 2)
                std::cout << "[INFO] Using cached measurements from '" << cachePath << "'\n" << std::flush;
            else
                std::cout << "[INFO] Resuming empty staging cache '" << stagingPath << "'\n" << std::flush;
        }

        if (rank == 0) {
            std::cout << separators::separator_major << "\nMeasurements – Input Parameters\n"
                << separators::separator_minor << '\n'
                << "• Energy source: " << cacheConfig.energySource << '\n'
                << "• Energy participants: Sequential=" << cacheConfig.energyParticipants.at("sequential")
                << ", Threads=" << cacheConfig.energyParticipants.at("threads")
                << ", MPI-1=" << cacheConfig.energyParticipants.at("mpi-1")
                << ", MPI-2=" << cacheConfig.energyParticipants.at("mpi-2")
                << ", MPI-4=" << cacheConfig.energyParticipants.at("mpi-4")
                << ", MPI-6=" << cacheConfig.energyParticipants.at("mpi-6") << '\n'
                << "• Energy backend scope: " << energy_backend_scope_name() << '\n'
                << "• MPI energy scope: " << cacheConfig.energyScope << '\n'
                << "• MPI stop-on-first-proof: a shared-memory atomic stops all active ranks\n"
                << "• MPI ranks: 1, 2, 4, 6 (one six-rank launch)\n"
                << "• Total mining workers: 12 (MPI per-rank: 12, 6, 3, 2)\n"
                << "• Trials per scenario per mode: " << measurementTrialCount << '\n'
                << "• Measurement parameters:\n"
                << "  › Fixed: difficulty = " << static_cast<unsigned int>(fixedDifficulty) << ", blocks = 5\n"
                << "  › Adaptive: initial difficulty = "
                << static_cast<unsigned int>(adaptiveInitialDifficulty)
                << ", blocks = 11 (retarget every 10 blocks)\n"
                << "• Cache CSV: " << cachePath << '\n'
                << separators::separator_major << '\n'
                << std::flush;
        }

        std::ofstream cacheOutput;
        int cacheReady = 1;
        std::string cacheOpenError;
        if (rank == 0 && cacheStatus != 2) {
            try {
                const std::filesystem::path stagingFile(stagingPath);
                if (!stagingFile.parent_path().empty())
                    std::filesystem::create_directories(stagingFile.parent_path());
                const std::ios::openmode mode = std::ios::out
                    | (cacheStatus == 1 || cacheStatus == 3 ? std::ios::app : std::ios::trunc);
                cacheOutput.open(stagingFile, mode);
                if (!cacheOutput) throw std::runtime_error("could not open staging cache for writing");
                if (cacheStatus == 0) {
                    writeMeasurementCacheHeader(cacheOutput, cacheConfig);
                    cacheOutput.flush();
                    if (!cacheOutput) throw std::runtime_error("could not write staging cache manifest");
                }
            } catch (const std::exception& error) {
                cacheReady = 0;
                cacheOpenError = error.what();
            }
        }

        checkMpi(MPI_Bcast(&cacheReady, 1, MPI_INT, 0, MPI_COMM_WORLD), "MPI_Bcast(cache output status)");
        if (!cacheReady) {
            broadcastRootMessage(cacheOpenError, rank);
            throw std::runtime_error("Rank 0 could not initialize the staging cache: " + cacheOpenError);
        }

        constexpr std::array scenarios{
            WorkloadScenario{"fixed", fixedDifficulty, 5},
            WorkloadScenario{"adaptive", adaptiveInitialDifficulty, 11}
        };
        for (const WorkloadScenario& scenario : scenarios) {
            if (rank == 0) printMeasurementsHeader(scenario.name);
            if (cacheStatus == 2) {
                for (const MeasurementRecord& record : allRecords) {
                    if (record.scenario != scenario.name) continue;
                    if (rank == 0) {
                        printCachedMeasurement(record);
                    }
                }
            } else {
                for (std::size_t trial = 1; trial <= measurementTrialCount; ++trial) {
                    const auto order = measurementOrderForTrial(trial);
                    bool trialDidWork = false;
                    for (std::size_t position = 0; position < order.size(); ++position) {
                        const MeasurementStrategy strategy = order[position];
                        int runConfiguration = 0;
                        if (rank == 0) {
                            const std::size_t mpiRanks = isMpiStrategy(strategy) ? mpiRanksFor(strategy) : 0;
                            runConfiguration = findMeasurementRecord(allRecords, scenario.name, trial,
                                measurementStrategyName(strategy), mpiRanks) == nullptr ? 1 : 0;
                        }
                        checkMpi(MPI_Bcast(&runConfiguration, 1, MPI_INT, 0, MPI_COMM_WORLD),
                                 "MPI_Bcast(resume configuration status)");
                        if (runConfiguration) {
                            trialDidWork = true;
                            MeasurementRecord record;
                            if (rank == 0) {
                                record.scenario = scenario.name;
                                record.trial = trial;
                                record.strategy = measurementStrategyName(strategy);
                                record.mpiRanks = isMpiStrategy(strategy) ? mpiRanksFor(strategy) : 0;
                                record.orderPosition = position + 1;
                                record.energyParticipants = cacheConfig.energyParticipants.at(record.strategy);
                                printMeasurementLabel(record);
                            }
                            const RunResult result = runConfiguredStrategy(
                                strategy, scenario, trial, position + 1, rank, worldSize,
                                options.noEnergy, energyMonitor, sharedStopSignal.get());
                            if (rank == 0) {
                                record.miningMicroseconds = result.miningMicroseconds;
                                record.energyJoules = result.energyJoules;
                                record.difficulties = result.difficulties;
                                allRecords.push_back(record);
                                writeMeasurementCacheRecord(cacheOutput, record);
                                if (!cacheOutput) throw std::runtime_error("Failed while writing staging cache CSV");
                                printMeasurement(record);
                            }
                        } else if (rank == 0) {
                            const MeasurementRecord* record = findMeasurementRecord(allRecords, scenario.name, trial,
                                measurementStrategyName(strategy),
                                isMpiStrategy(strategy) ? mpiRanksFor(strategy) : 0);
                            if (!record) throw std::logic_error("Resume schedule skipped a missing record");
                            printCachedMeasurement(*record);
                        }
                    }
                    if (trialDidWork && trial < measurementTrialCount)
                        std::this_thread::sleep_for(std::chrono::seconds(5));
                }
            }
            if (rank == 0) {
                std::vector<MeasurementRecord> scenarioRecords;
                for (const MeasurementRecord& record : allRecords)
                    if (record.scenario == scenario.name) scenarioRecords.push_back(record);
                std::cout << separators::separator_minor << '\n' << std::flush;
                printRobustSummary(scenario.name, scenarioRecords, modes);
            }
        }

        if (rank == 0 && cacheStatus != 2) {
            cacheOutput.flush();
            cacheOutput.close();
            const std::size_t expectedRecords = measurementTrialCount * modes.size() * scenarios.size();
            if (allRecords.size() != expectedRecords)
                throw std::runtime_error("Campaign did not produce all expected cache records");
            std::ifstream stagedInput(stagingPath);
            std::string validationError;
            const auto stagedCache = readMeasurementCache(stagedInput, cacheConfig, stagingPath, validationError);
            if (!stagedCache || stagedCache->state != MeasurementCacheState::Complete)
                throw std::runtime_error("Completed staging cache failed validation: " + validationError);
            if (!commitMeasurementCacheStage(stagingPath, cachePath, validationError))
                throw std::runtime_error(validationError);
            std::cout << "[INFO] Measurement cache atomically committed to " << cachePath << '\n' << std::flush;
        } else if (rank == 0) {
            std::cout << "[INFO] Reused complete cached measurements; no mining was performed.\n" << std::flush;
        }
        if (rank == 0)
            std::cout << separators::separator_major << std::flush;

        checkMpi(MPI_Finalize(), "MPI_Finalize");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[MPI rank " << rank << "] " << error.what() << '\n';
        MPI_Abort(MPI_COMM_WORLD, 1);
        std::cerr << separators::separator_major;
        return 1;
    }
}