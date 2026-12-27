#include "Blockchain.h"

#include <limits>
#include <stdexcept>

Blockchain::Blockchain() {
    Block genesis(0, "LendLoop", 0, "0", 0);
    genesis.hash = genesis.calculateHash();
    blocks.push_back(genesis);
}

Block Blockchain::createCandidate(const std::string& data, int difficulty, std::int64_t timestamp) const {
    if (tip().index == std::numeric_limits<int>::max()) {
        throw std::overflow_error("Block index exhausted");
    }
    return Block(tip().index + 1, data, timestamp, tip().hash, difficulty);
}

bool Blockchain::addBlock(const Block& block) {
    if (!validateBlock(block, tip())) {
        return false;
    }
    blocks.push_back(block);
    return true;
}

bool Blockchain::validateBlock(const Block& current, const Block& previous) {
    return previous.index < std::numeric_limits<int>::max()
        && current.index == previous.index + 1
        && current.previousHash == previous.hash
        && current.meetsDifficulty(current.hash)
        && current.hash == current.calculateHash();
}

bool Blockchain::validateChain(const std::vector<Block>& chain) {
    if (chain.empty()) {
        return false;
    }
    const Block& genesis = chain.front();
    if (genesis.index != 0 || genesis.previousHash != "0" || genesis.difficulty != 0
        || genesis.data != "LendLoop" || genesis.timestamp != 0 || genesis.nonce != 0
        || !genesis.meetsDifficulty(genesis.hash) || genesis.hash != genesis.calculateHash()) {
        return false;
    }
    for (std::size_t i = 1; i < chain.size(); ++i) {
        if (!validateBlock(chain[i], chain[i - 1])) {
            return false;
        }
    }
    return true;
}
