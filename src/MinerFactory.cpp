#include "MinerFactory.hpp"

std::unique_ptr<Miner> MinerFactory::create(const SequentialMiningSettings&) {
    return std::make_unique<SequentialMiner>();
}

std::unique_ptr<Miner> MinerFactory::create(const ThreadedMiningSettings& settings) {
    return std::make_unique<ThreadedMiner>(settings.workers);
}

std::unique_ptr<Miner> MinerFactory::create(
    const MpiMiningSettings& settings,
    const MpiRank rank,
    const MpiWorldSize worldSize
) {
    return std::make_unique<MPIMiner>(settings.workers, rank, worldSize);
}