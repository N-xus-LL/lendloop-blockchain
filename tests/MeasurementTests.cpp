#include <cmath>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "EnergyMonitor.hpp"
#include "MeasurementCache.hpp"
#include "MeasurementStats.hpp"

namespace {

void check(const bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void testTimingStatistics() {
    const TimingStatistics stats = calculateTimingStatistics({10, 20, 30, 40});
    check(stats.meanMicroseconds == 25.0, "Wrong arithmetic mean");
    check(stats.medianMicroseconds == 25.0, "Wrong even-sized median");

    const TimingStatistics oddStats = calculateTimingStatistics({10, 30, 20});
    check(oddStats.medianMicroseconds == 20.0, "Wrong odd-sized median");
}

void testComparisons() {
    check(calculateSpeedup(1000, 250) == 4.0, "Wrong speedup ratio");
    check(std::abs(calculateEnergyChangePercent(10, 8) + 20.0) < 1e-9,
          "Wrong energy change percentage");
}

void testRaplCounterWraparound() {
    check(raplCounterDelta(950, 25, 1000) == 75, "Wrong wrapped RAPL energy delta");
    check(raplCounterDelta(25, 950, 1000) == 925, "Wrong ordinary RAPL energy delta");
}

void testEnergyMonitorWindows() {
    EnergyMonitor monitor;
    check(!monitor.end_window("missing").cpu_total_mj.has_value(),
          "An energy window without a baseline must be unavailable");
    monitor.begin_window("test");
    const EnergyMetrics metrics = monitor.end_window("test");
    if (metrics.cpu_total_mj)
        check(*metrics.cpu_total_mj >= 0.0, "Energy deltas must be non-negative");
    check(!monitor.end_window("test").cpu_total_mj.has_value(),
          "Ending an energy window must consume its baseline");
}

void testMeasurementCacheRoundTrip() {
    MeasurementCacheConfig config;
    config.mode = "threads";
    config.repetitions = 1;
    config.mpiRanks = 1;
    config.workers = 4;
    config.energyParticipants = 1;
    config.energySource = "test sensor";
    config.fixedDifficulty = 6;
    config.fixedBlocks = 1;
    config.adaptiveInitialDifficulty = 5;
    config.adaptiveBlocks = 11;

    std::vector<MeasurementRecord> expected{
        {"fixed", 1, "sequential", 1, 1, 1200, 0.125, {6}},
        {"fixed", 1, "threads", 2, 1, 900, 0.100, {6}},
        {"adaptive", 1, "sequential", 1, 1, 2100, std::nullopt, {5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 6}},
        {"adaptive", 1, "threads", 2, 1, 1500, 0.200, {5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 6}}
    };

    std::stringstream cache;
    writeMeasurementCacheHeader(cache);
    for (const MeasurementRecord& record : expected)
        writeMeasurementCacheRecord(cache, config, record);

    const std::vector<std::string> modes{"sequential", "threads"};
    std::string error;
    cache.seekg(0);
    const auto loaded = readMeasurementCache(cache, config, modes, error);
    check(loaded.has_value(), "A complete measurement cache must load");
    check(loaded->size() == expected.size(), "Cache round-trip lost measurements");
    check((*loaded)[2].energyJoules == std::nullopt, "Missing energy must survive cache round-trip");
    check((*loaded)[3].difficulties == expected[3].difficulties,
          "Adaptive difficulty history must survive cache round-trip");
    const std::string cacheFilename = measurementCacheFilename(config);
    check(cacheFilename.find("trials_1-mpiRanks_1") != std::string::npos,
          "Cache filename must encode the effective configuration");
    check(cacheFilename.ends_with("-energySource_test_sensor-energyParticipants_1.csv"),
          "Energy participants must follow the energy source at the end of the cache filename");

    std::stringstream incompleteCache;
    writeMeasurementCacheHeader(incompleteCache);
    for (std::size_t index = 0; index + 1 < expected.size(); ++index)
        writeMeasurementCacheRecord(incompleteCache, config, expected[index]);
    error.clear();
    check(!readMeasurementCache(incompleteCache, config, modes, error).has_value(),
          "An incomplete measurement cache must be rejected");

    MeasurementCacheConfig differentConfig = config;
    ++differentConfig.workers;
    cache.clear();
    cache.seekg(0);
    error.clear();
    check(!readMeasurementCache(cache, differentConfig, modes, error).has_value(),
          "A cache from a different configuration must be rejected");
}

} // namespace

int main() {
    testTimingStatistics();
    std::cout << "[PASS] Timing statistics\n";
    testComparisons();
    std::cout << "[PASS] Speedup and energy comparisons\n";
    testRaplCounterWraparound();
    std::cout << "[PASS] RAPL counter wraparound\n";
    testEnergyMonitorWindows();
    std::cout << "[PASS] Energy monitor windows\n";
    testMeasurementCacheRoundTrip();
    std::cout << "[PASS] Measurement cache round-trip and validation\n";
    std::cout << "All measurement tests passed.\n";
}