#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "EnergyMonitor.hpp"
#include "MeasurementCache.hpp"
#include "MeasurementSchedule.hpp"
#include "MeasurementStats.hpp"
#include "Separators.hpp"
#include "TestReporting.hpp"

namespace {

void check(const bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void testTimingStatistics() {
    const TimingStatistics stats = calculateTimingStatistics({10, 20, 30, 40});
    check(stats.medianMicroseconds == 25.0, "Wrong even-sized median");

    const TimingStatistics oddStats = calculateTimingStatistics({10, 30, 20});
    check(oddStats.medianMicroseconds == 20.0, "Wrong odd-sized median");
    check(stats.firstQuartileMicroseconds == 17.5 && stats.thirdQuartileMicroseconds == 32.5,
          "Wrong linearly interpolated timing quartiles");

    const DistributionStatistics distribution = calculateDistributionStatistics({1, 2, 3, 4});
    check(distribution.median == 2.5 && distribution.firstQuartile == 1.75
          && distribution.thirdQuartile == 3.25,
          "Wrong linearly interpolated distribution statistics");
}

void testComparisons() {
    check(calculateSpeedup(1000, 250) == 4.0, "Wrong speedup ratio");
    check(std::abs(calculateEnergyChangePercent(10, 8) + 20.0) < 1e-9,
          "Wrong energy change percentage");
}

void testPairedTrialRatios() {
    const std::vector<TrialMeasurement> baseline{
        {1, 100, 10.0}, {2, 200, 20.0}, {3, 300, std::nullopt}
    };
    const std::vector<TrialMeasurement> comparison{
        {3, 100, 30.0}, {1, 50, 8.0}, {2, 400, std::nullopt}
    };
    const PairedComparisonStatistics paired = calculatePairedComparison(baseline, comparison);
    check(paired.trials.size() == 3 && paired.trials[0].trialId == 3
          && paired.trials[1].trialId == 1 && paired.trials[2].trialId == 2,
          "Pairing must preserve comparison record order and original trial IDs");
    check(paired.trials[0].speedup == 3.0 && paired.trials[1].speedup == 2.0
          && paired.trials[2].speedup == 0.5,
          "Paired speedups must match records by trial ID rather than sorted position");
    check(paired.fasterCount == 2 && paired.runtimePairCount == 3
          && paired.speedup.median == 2.0,
          "Wrong paired speedup summary");
    check(paired.energyPairCount == 1 && paired.lowerEnergyCount == 1
          && paired.energyChange && std::abs(paired.energyChange->median + 20.0) < 1e-9,
          "Missing energy must be dropped only from the energy comparison");

}

void testMeasurementScheduleAndWorkers() {
    check(workersPerRankFor(MeasurementStrategy::Threads) == 12,
          "Threads must use exactly 12 mining workers");
    const std::array<std::size_t, 4> ranks{1, 2, 4, 6};
    const std::array<std::size_t, 4> workers{12, 6, 3, 2};
    const std::array<MeasurementStrategy, 4> mpiStrategies{
        MeasurementStrategy::Mpi1, MeasurementStrategy::Mpi2,
        MeasurementStrategy::Mpi4, MeasurementStrategy::Mpi6
    };
    for (std::size_t index = 0; index < mpiStrategies.size(); ++index) {
        check(mpiRanksFor(mpiStrategies[index]) == ranks[index], "Wrong MPI rank variant");
        check(workersPerRankFor(mpiStrategies[index]) == workers[index],
              "Wrong per-rank worker allocation");
        check(workersPerRankFor(mpiStrategies[index]) * ranks[index] == totalMiningWorkers,
              "MPI worker allocation must total 12");
    }

    for (std::size_t trial = 1; trial <= measurementTrialCount; ++trial) {
        const auto order = measurementOrderForTrial(trial);
        for (std::size_t position = 0; position < order.size(); ++position)
            check(order[position] == measurementBaseOrder[(trial - 1 + position) % order.size()],
                  "Trial schedule is not the expected cyclic rotation");
    }
    check(measurementOrderForTrial(7) == measurementBaseOrder,
          "The six-mode schedule must repeat after six trial rotations");
}

void testRaplCounterWraparound() {
    check(raplCounterDelta(950, 25, 1000) == 75, "Wrong wrapped RAPL energy delta");
    check(raplCounterDelta(25, 950, 1000) == 925, "Wrong ordinary RAPL energy delta");
}

void testEnergyMonitorWindows() {
    check(energy_backend_scope() != EnergyBackendScope::Unavailable,
          "The current platform energy backend should expose its scope");
#if defined(__APPLE__)
    check(energy_backend_scope() == EnergyBackendScope::Process,
          "macOS energy readings must be process-scoped");
#elif defined(__linux__)
    check(energy_backend_scope() == EnergyBackendScope::Package,
          "Linux RAPL readings must be labeled package-scoped");
#endif
    EnergyMonitor monitor;
    check(!monitor.end_window("missing").energy_mj.has_value(),
          "An energy window without a baseline must be unavailable");
    monitor.begin_window("test");
    const EnergyMetrics metrics = monitor.end_window("test");
    if (metrics.energy_mj)
        check(*metrics.energy_mj >= 0.0, "Energy deltas must be non-negative");
    check(!monitor.end_window("test").energy_mj.has_value(),
          "Ending an energy window must consume its baseline");
}

void testMeasurementCacheRoundTrip() {
    MeasurementCacheConfig config;
    config.trialCount = 1;
    config.totalWorkers = 4;
    config.mpiRanks = {1};
    config.baseOrder = {"sequential", "threads"};
    config.energyParticipants = {
        {"sequential", 1}, {"threads", 1}, {"mpi-1", 1}, {"mpi-2", 2},
        {"mpi-4", 4}, {"mpi-6", 6}
    };
    config.energySource = "test sensor";
    config.fixedDifficulty = 6;
    config.fixedBlocks = 5;
    config.adaptiveInitialDifficulty = 5;
    config.adaptiveBlocks = 11;

    std::vector<MeasurementRecord> expected{
        {"fixed", 1, "sequential", 0, 1, 1, 1200, 0.125, {6, 6, 6, 6, 6}},
        {"fixed", 1, "threads", 0, 2, 1, 900, 0.100, {6, 6, 6, 6, 6}},
        {"adaptive", 1, "sequential", 0, 1, 1, 2100, std::nullopt, {5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 6}},
        {"adaptive", 1, "threads", 0, 2, 1, 1500, 0.200, {5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 6}}
    };

    std::stringstream cache;
    writeMeasurementCacheHeader(cache, config);
    for (const MeasurementRecord& record : expected)
        writeMeasurementCacheRecord(cache, record);

    std::string error;
    cache.seekg(0);
    const auto loaded = readMeasurementCache(cache, config, measurementCacheFilename(config), error);
    if (!loaded) throw std::runtime_error("A complete measurement cache must load: " + error);
    check(loaded->state == MeasurementCacheState::Complete && loaded->records.size() == expected.size(),
          "Complete cache classification or round-trip failed");
    check(loaded->records[2].energyJoules == std::nullopt, "Missing energy must survive cache round-trip");
    check(loaded->records[3].difficulties == expected[3].difficulties,
          "Adaptive difficulty history must survive cache round-trip");
    const std::string identity = measurementCacheIdentity(config);
    if (identity.size() != 64
        || identity != "a869cb15054a35b61a78e5fa09a0d5a9975654f4d1015778cbcdc95972685ad8"
        || !measurementCacheFilename(config).ends_with(identity.substr(0, 12) + ".csv")
        || !measurementCacheStagingFilename(config).ends_with(identity.substr(0, 12) + ".staging.csv")
        || !std::filesystem::path(measurementCacheFilename(config)).parent_path().empty()
        || !std::filesystem::path(measurementCacheStagingFilename(config)).parent_path().empty())
        throw std::runtime_error("Cache and staging filenames must use the parameter SHA-256 identity: "
                                 + identity);

    std::istringstream manifestLines(cache.str());
    std::string line;
    bool foundCsvHeader = false;
    while (std::getline(manifestLines, line)) {
        if (line.starts_with('#')) continue;
        foundCsvHeader = line == "scenario,trial,strategy,mpi_ranks,order_position,energy_participants,runtime_us,energy_j,actual_difficulties";
        break;
    }
    check(foundCsvHeader, "All manifest lines must be comments before the CSV header");
    const std::string manifest = canonicalMeasurementManifest(config);
    check(manifest.find("energy_participants.mpi-4=4\n") != std::string::npos
          && manifest.find("energy_scope=" + config.energyScope + "\n") != std::string::npos,
          "Manifest must identify per-MPI-configuration participants and the energy scope");

    std::stringstream incompleteCache;
    writeMeasurementCacheHeader(incompleteCache, config);
    for (std::size_t index = 0; index + 1 < expected.size(); ++index)
        writeMeasurementCacheRecord(incompleteCache, expected[index]);
    error.clear();
    incompleteCache.seekg(0);
    const auto partial = readMeasurementCache(incompleteCache, config, measurementCacheStagingFilename(config), error);
    check(partial && partial->state == MeasurementCacheState::Partial && partial->records.size() == 3,
          "A valid partial staging cache must be classified for resume");
    std::stringstream partialWithInterruptedRow(incompleteCache.str() + "fixed,1,threads,0,2,1,99");
    error.clear();
    const auto interrupted = readMeasurementCache(partialWithInterruptedRow, config,
        measurementCacheStagingFilename(config), error);
    check(interrupted && interrupted->state == MeasurementCacheState::Partial
          && interrupted->records.size() == 3,
          "An interrupted trailing row must be ignored so the missing key can be resumed");

    std::stringstream resumedCache;
    writeMeasurementCacheHeader(resumedCache, config);
    for (std::size_t index = 0; index + 1 < expected.size(); ++index)
        writeMeasurementCacheRecord(resumedCache, expected[index]);
    writeMeasurementCacheRecord(resumedCache, expected.back());
    error.clear();
    resumedCache.seekg(0);
    const auto resumed = readMeasurementCache(resumedCache, config, measurementCacheStagingFilename(config), error);
    check(resumed && resumed->state == MeasurementCacheState::Complete
          && resumed->records.size() == expected.size(),
          "Appending only the missing partial row must produce a complete cache without duplicates");

    std::string tamperedText = cache.str();
    const std::size_t difficultyLine = tamperedText.find("# fixed_difficulty=6");
    check(difficultyLine != std::string::npos, "Expected fixed difficulty in cache manifest");
    tamperedText[difficultyLine + std::string("# fixed_difficulty=").size()] = '7';
    std::stringstream tampered(tamperedText);
    error.clear();
    check(!readMeasurementCache(tampered, config, measurementCacheFilename(config), error).has_value(),
          "A tampered manifest must fail its digest validation");

    std::string truncatedText = cache.str();
    const std::size_t headerStart = truncatedText.find("scenario,trial,strategy");
    check(headerStart != std::string::npos, "Expected CSV header in cache");
    truncatedText.resize(headerStart);
    std::stringstream truncated(truncatedText);
    error.clear();
    check(!readMeasurementCache(truncated, config, measurementCacheFilename(config), error).has_value(),
          "A truncated manifest/header must be rejected");

    MeasurementCacheConfig differentConfig = config;
    ++differentConfig.totalWorkers;
    std::stringstream mismatch(cache.str());
    error.clear();
    check(!readMeasurementCache(mismatch, differentConfig, measurementCacheFilename(config), error).has_value(),
          "A cache from a different configuration must be rejected");
    std::stringstream wrongFilename(cache.str());
    error.clear();
    check(!readMeasurementCache(wrongFilename, config, "wrong-identity.csv", error).has_value(),
          "A manifest whose filename has the wrong identity must be rejected");
}

void testMeasurementCacheAtomicOperations() {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path directory = std::filesystem::current_path()
        / ("measurement-cache-test-" + std::to_string(unique));
    check(std::filesystem::create_directory(directory), "Could not create isolated cache test directory");
    const std::string staging = (directory / "sample.staging.csv").string();
    const std::string final = (directory / "sample.csv").string();
    const std::string tail = (directory / "tail.staging.csv").string();
    std::string error;

    {
        std::ofstream tailOutput(tail, std::ios::binary);
        tailOutput << "manifest\ncomplete row\nincomplete row";
    }
    check(repairMeasurementCacheStageTail(tail, error), "Could not repair an interrupted cache tail");
    {
        std::ifstream tailInput(tail, std::ios::binary);
        std::string contents{std::istreambuf_iterator<char>(tailInput), std::istreambuf_iterator<char>()};
        check(contents == "manifest\ncomplete row\n", "Tail repair must truncate only the incomplete final row");
    }

    {
        std::ofstream finalOutput(final);
        std::ofstream stageOutput(staging);
        finalOutput << "previous final";
        stageOutput << "interrupted stage";
    }
    check(removeMeasurementCacheStage(staging, error), "Recompute could not remove its staging cache");
    check(!std::filesystem::exists(staging) && std::filesystem::exists(final),
          "Recompute must preserve the prior final cache");

    {
        std::ofstream stageOutput(staging);
        stageOutput << "complete replacement";
    }
    check(commitMeasurementCacheStage(staging, final, error), "Atomic staging cache replacement failed");
    std::ifstream finalInput(final);
    std::string contents;
    std::getline(finalInput, contents);
    check(contents == "complete replacement" && !std::filesystem::exists(staging),
          "Atomic commit must replace final data and consume the staging file");
    check(!commitMeasurementCacheStage(staging, final, error),
          "A missing staging file must not replace the completed final cache");
    std::ifstream preservedFinal(final);
    contents.clear();
    std::getline(preservedFinal, contents);
    check(contents == "complete replacement", "A failed replacement must preserve the prior final cache");

    std::filesystem::remove_all(directory);
}

struct MeasurementTest {
    std::string name;
    std::function<void()> function;
    bool passed = false;
    std::string failureMessage;
};

void runMeasurementTest(MeasurementTest& test,
                        const std::size_t outputLength,
                        const std::size_t longestName) {
    try {
        test.function();
        test.passed = true;
    } catch (const std::exception& error) {
        test.failureMessage = error.what();
    } catch (...) {
        test.failureMessage = "Unknown exception";
    }

    std::cout << test_reporting::formatTestLine(
        test.name, test.passed ? "SUCCESS" : "FAILURE", outputLength, longestName) << '\n';
    if (!test.passed) std::cout << "  " << test.failureMessage << '\n';
}

} // namespace

int main() {
    std::vector<MeasurementTest> tests{
        {"Measurement Schedule and Worker Allocation", testMeasurementScheduleAndWorkers},
        {"Timing Statistics", testTimingStatistics},
        {"Speedup and Energy Comparisons", testComparisons},
        {"Trial-ID Paired Ratios", testPairedTrialRatios},
        {"RAPL Counter Wraparound", testRaplCounterWraparound},
        {"Energy Monitor Windows", testEnergyMonitorWindows},
        {"Measurement Cache Manifest and Partial Classification", testMeasurementCacheRoundTrip},
        {"Measurement Cache Stage Reset and Atomic Replacement", testMeasurementCacheAtomicOperations},
    };

    std::size_t longestName = 0;
    for (const MeasurementTest& test : tests)
        longestName = std::max(longestName, test.name.size());

    std::cout
        << separators::separator_major << '\n'
        << "LOOPCHAIN – TESTS: MEASUREMENT" << '\n'
        << separators::separator_minor << '\n';

    const std::size_t outputLength = test_reporting::defaultOutputLength(longestName);
    for (MeasurementTest& test : tests)
        runMeasurementTest(test, outputLength, longestName);

    std::size_t passedTests = 0;
    for (const MeasurementTest& test : tests)
        if (test.passed) ++passedTests;

    std::cout
        << separators::separator_minor << '\n'
        << "• Tests Passed: " << passedTests << '/' << tests.size() << '\n'
        << separators::separator_major << std::flush;
    return passedTests == tests.size() ? 0 : 1;
}