#pragma once

#include "Block.h"
#include <vector>

class Blockchain {
public:
    Blockchain();
    const Block& tip() const { return blocks.back(); }
    const std::vector<Block>& getBlocks() const { return blocks; }

    Block createCandidate(const std::string& data, int difficulty, std::int64_t timestamp) const;
    bool addBlock(const Block& block);
    static bool validateBlock(const Block& current, const Block& previous);
    static bool validateChain(const std::vector<Block>& chain);
    bool validateChain() const { return validateChain(blocks); }

private:
    std::vector<Block> blocks;
};
