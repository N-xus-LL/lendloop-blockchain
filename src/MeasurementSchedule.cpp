#include <stdexcept>
#include "MeasurementSchedule.hpp"

std::array<MeasurementStrategy, measurementBaseOrder.size()>
measurementOrderForTrial(const std::size_t oneBasedTrial) {
    if (oneBasedTrial == 0 || oneBasedTrial > measurementTrialCount)
        throw std::out_of_range("Measurement trial must be between 1 and 25");

    std::array<MeasurementStrategy, measurementBaseOrder.size()> order{};
    const std::size_t offset = (oneBasedTrial - 1) % measurementBaseOrder.size();
    for (std::size_t index = 0; index < order.size(); ++index)
        order[index] = measurementBaseOrder[(offset + index) % order.size()];
    return order;
}

std::size_t mpiRanksFor(const MeasurementStrategy strategy) {
    switch (strategy) {
        case MeasurementStrategy::Mpi1: return 1;
        case MeasurementStrategy::Mpi2: return 2;
        case MeasurementStrategy::Mpi4: return 4;
        case MeasurementStrategy::Mpi6: return 6;
        case MeasurementStrategy::Sequential:
        case MeasurementStrategy::Threads:
            return 0;
    }
    throw std::invalid_argument("Unknown measurement strategy");
}

std::size_t workersPerRankFor(const MeasurementStrategy strategy) {
    if (strategy == MeasurementStrategy::Threads) return totalMiningWorkers;
    if (strategy == MeasurementStrategy::Sequential) return 1;
    const std::size_t ranks = mpiRanksFor(strategy);
    if (ranks == 0 || totalMiningWorkers % ranks != 0)
        throw std::invalid_argument("MPI rank count must divide the total mining worker count");
    return totalMiningWorkers / ranks;
}

const char* measurementStrategyName(const MeasurementStrategy strategy) noexcept {
    switch (strategy) {
        case MeasurementStrategy::Sequential: return "sequential";
        case MeasurementStrategy::Threads: return "threads";
        case MeasurementStrategy::Mpi1: return "mpi-1";
        case MeasurementStrategy::Mpi2: return "mpi-2";
        case MeasurementStrategy::Mpi4: return "mpi-4";
        case MeasurementStrategy::Mpi6: return "mpi-6";
    }
    return "unknown";
}