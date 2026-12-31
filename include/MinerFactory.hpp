#pragma once
#include <memory>
#include "Config.hpp"
#include "Miner.hpp"

class MinerFactory {
public:
    [[nodiscard]] static std::unique_ptr<Miner> create(const SequentialMiningSettings& settings);
    [[nodiscard]] static std::unique_ptr<Miner> create(const ThreadedMiningSettings& settings);
    [[nodiscard]] static std::unique_ptr<Miner> create(
        const MpiMiningSettings& settings,
        MPI_Comm communicator,
        MPI_Comm completionCommunicator,
        MpiRank rank,
        MpiWorldSize groupSize,
        SharedStopSignal* sharedStopSignal = nullptr
    );
};