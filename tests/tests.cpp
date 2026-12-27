#include "Blockchain.h"
#include "Miner.h"

#include <iostream>
#include <stdexcept>

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void expectRejected(Blockchain& chain, const Block& block) {
    const auto size = chain.getBlocks().size();
    check(!chain.addBlock(block), "Accepted invalid block");
    check(chain.getBlocks().size() == size, "Rejection changed chain size");
}

void testMining() {
    // SHA-256 of "12loan34567089", calculated independently of the block code.
    Block sample(12, "loan", 345, "67", 0);
    sample.nonce = 89;
    check(sample.calculateHash() == "22e8844fa6ff170859280a493ed333f16448d3ff3d70392ad14b50822f8d3b82",
          "Wrong field order or SHA-256 digest");

    Blockchain chain;
    check(chain.validateChain() && chain.tip().index == 0 && chain.tip().previousHash == "0",
          "Invalid genesis");
    const auto candidate = chain.createCandidate("Borrow drill", 2, 1700000000);
    const auto first = Miner::mineSequential(candidate);
    check(first.hash.starts_with("00") && first.timestamp == candidate.timestamp, "Invalid sequential result");
    for (std::uint64_t n = 0; n < first.nonce; ++n) {
        check(!candidate.calculateHashForNonce(n).starts_with("00"), "Skipped valid nonce");
    }
    check(Miner::mineParallel(candidate, 1).nonce == first.nonce, "One worker skipped a nonce");
    check(chain.addBlock(first), "Sequential append failed");

    const auto next = chain.createCandidate("Return drill", 3, 1700000001);
    const auto second = Miner::mineParallel(next, 4);
    check(second.hash.starts_with("000") && second.timestamp == next.timestamp, "Invalid parallel result");
    check(chain.addBlock(second) && chain.validateChain(), "Parallel append failed");

    auto copy = chain.getBlocks();
    copy[1].data = "Changed";
    check(!Blockchain::validateChain(copy), "Missed tampered middle block");
    copy = chain.getBlocks();
    copy[0].hash[0] = 'x';
    check(!Blockchain::validateChain(copy), "Missed tampered genesis");
    check(!Blockchain::validateChain({}), "Accepted empty chain");
    check(chain.validateChain(), "Original chain changed");
}

void testRejection() {
    Blockchain chain;
    const auto valid = Miner::mineSequential(chain.createCandidate("Loan", 0, 100));
    check(valid.nonce == 0, "Difficulty zero should succeed immediately");
    auto bad = valid;
    bad.index++;
    bad.hash = bad.calculateHash();
    expectRejected(chain, bad);
    bad = valid;
    bad.previousHash = std::string(64, '0');
    bad.hash = bad.calculateHash();
    expectRejected(chain, bad);
    bad = valid;
    bad.data += "!";
    expectRejected(chain, bad);
    bad = valid;
    bad.hash = std::string(64, '0');
    expectRejected(chain, bad);
    bad.hash = "abc";
    expectRejected(chain, bad);

    bad = valid;
    bad.difficulty = 64;
    bad.hash = bad.calculateHash();
    check(bad.meetsDifficulty(std::string(64, '0')), "Difficulty 64 should be valid");
    expectRejected(chain, bad);
    for (int difficulty : {-1, 65}) {
        bad.difficulty = difficulty;
        bad.hash = bad.calculateHash();
        expectRejected(chain, bad);
        try {
            Miner::mineSequential(bad);
            check(false, "Mined invalid difficulty");
        } catch (const std::invalid_argument&) {}
    }
    try {
        Miner::mineParallel(valid, 0);
        check(false, "Accepted zero threads");
    } catch (const std::invalid_argument&) {}
}

int main() {
    try {
        testMining();
        testRejection();
        std::cout << "All blockchain checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
