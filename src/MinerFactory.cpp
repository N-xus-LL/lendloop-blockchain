#include "MinerFactory.hpp"

std::unique_ptr<Miner> MinerFactory::create(const SequentialMiningSettings&) {
    return std::make_unique<SequentialMiner>();
}

std::unique_ptr<Miner> MinerFactory::create(const ThreadedMiningSettings& settings) {
    return std::make_unique<ThreadedMiner>(settings.workers);
}

std::unique_ptr<Miner> MinerFactory::create(
    const MpiMiningSettings& settings,
    const MPI_Comm communicator,
    const MPI_Comm completionCommunicator,
    const MpiRank rank,
    const MpiWorldSize groupSize,
    SharedStopSignal* sharedStopSignal
) {
    return std::make_unique<MPIMiner>(settings.workers, communicator, completionCommunicator,
                                     rank, groupSize, NonceRange{}, sharedStopSignal);
}