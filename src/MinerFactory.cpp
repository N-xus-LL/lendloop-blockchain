#include "MinerFactory.hpp"
#include <stdexcept>

std::unique_ptr<Miner> MinerFactory::create(Mode mode, std::size_t workerCount, int rank, int worldSize) {
    if (workerCount == 0) throw std::invalid_argument("Expected a positive worker count");

    switch (mode) {
        case Mode::Sequential: return std::make_unique<SequentialMiner>();
        case Mode::Threads:    return std::make_unique<ThreadedMiner>(workerCount);
        case Mode::MPI:        return std::make_unique<MPIMiner>(workerCount, rank, worldSize);
    }

    throw std::logic_error("Unhandled Mode");
}