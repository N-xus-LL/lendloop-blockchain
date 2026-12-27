#pragma once
#include <memory>
#include "Config.hpp"
#include "Miner.hpp"

class MinerFactory {
public:
    [[nodiscard]] static std::unique_ptr<Miner> create(Mode mode, std::size_t workerCount, int rank, int worldSize);
};