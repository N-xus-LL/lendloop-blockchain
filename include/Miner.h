#pragma once

#include "Block.h"

class Miner {
public:
    static Block mineSequential(const Block& candidate);
    static Block mineParallel(const Block& candidate, unsigned int threadCount);
};
