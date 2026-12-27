#include <cstddef>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include "BlockSerialization.hpp"
#include "Blockchain.hpp"
#include "Config.hpp"
#include "Miner.hpp"
#include "MinerFactory.hpp"

namespace {

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void expectRejected(Blockchain& chain, const Block& block) {
    const auto size = chain.blocks().size();
    check(!chain.appendBlock(block), "Accepted invalid block");
    check(chain.blocks().size() == size, "Rejection changed chain size");
}

// Builds argc/argv from string literals. std::string::data() is non-const in C++17+,
// so this hands parseConfig the mutable char* it wants without manual char[] arrays
struct Argv {
    std::vector<std::string> storage;
    std::vector<char*> argv;

    explicit Argv(std::initializer_list<const char*> args) {
        storage.reserve(args.size());
        for (const char* a : args) storage.emplace_back(a);
        argv.reserve(storage.size());
        for (auto& s : storage) argv.push_back(s.data());
    }

    [[nodiscard]] int argc() const { return static_cast<int>(argv.size()); }
};

void testBlockSerialization() {
    Block original(42, -123456789, std::string("Loan\0Event", 10), "prev-hash", 7);
    original.nonce = 987654321;
    original.hash = std::string(64, 'a');

    const auto packed = packBlock(original);
    const Block restored = unpackBlock(packed);
    check(restored.index == original.index, "Serialization changed block index");
    check(restored.nonce == original.nonce, "Serialization changed block nonce");
    check(restored.timestamp == original.timestamp, "Serialization changed timestamp");
    check(restored.data == original.data, "Serialization changed block data");
    check(restored.previousHash == original.previousHash, "Serialization changed previous hash");
    check(restored.hash == original.hash, "Serialization changed block hash");
    check(restored.difficulty == original.difficulty, "Serialization changed difficulty");

    auto truncated = packed;
    truncated.pop_back();
    try {
        (void)unpackBlock(truncated);
        check(false, "Accepted a truncated packed block");
    } catch (const std::invalid_argument&) {}
}

void testMining() {
    // SHA-256 of "12loan34567089", calculated independently of the block code
    Block sample(12, 345, "loan", "67", 0);
    sample.nonce = 89;
    check(sample.calculateHash() == "22e8844fa6ff170859280a493ed333f16448d3ff3d70392ad14b50822f8d3b82",
        "Wrong field order or SHA-256 digest" );

    Blockchain chain(2);    // difficulty 2 ≈ 256 hashes ≈ instant; keep low for tests
    check(chain.validateChain() && chain.tip().index == 0 && chain.tip().previousHash == "0",
          "Invalid genesis");

    auto sequentialMiner   = MinerFactory::create(Mode::Sequential, 1, 0, 1);
    auto singleWorkerMiner = MinerFactory::create(Mode::Threads, 1, 0, 1);
    auto threadedMiner     = MinerFactory::create(Mode::Threads, 4, 0, 1);

    check(dynamic_cast<SequentialMiner*>(sequentialMiner.get()) != nullptr,
          "Factory did not create the sequential strategy");
    check(dynamic_cast<ThreadedMiner*>(threadedMiner.get()) != nullptr,
          "Factory did not create the threaded strategy");

    const auto candidate = chain.createCandidate("Borrow drill", 1700000000);
    const auto first = sequentialMiner->mine(candidate);

    check(first.hash.starts_with("00") && first.timestamp == candidate.timestamp,
          "Invalid sequential result");
    for (std::uint64_t n = 0; n < first.nonce; ++n) {
        check(!candidate.calculateHashForNonce(n).starts_with("00"), "Skipped valid nonce");
    }
    check(singleWorkerMiner->mine(candidate).nonce == first.nonce, "One worker skipped a nonce");
    check(chain.appendBlock(first), "Sequential append failed");

    const auto next = chain.createCandidate("Return drill", 1700000001);
    const auto second = threadedMiner->mine(next);

    // Threaded miner returns *some* valid nonce, not necessarily the smallest
    // What must hold: the block is internally consistent and meets difficulty
    check(second.hash.starts_with("00"), "Invalid parallel result");
    check(second.timestamp == next.timestamp, "Parallel timestamp changed");
    check(second.hash == next.calculateHashForNonce(second.nonce),
          "Parallel hash does not match its nonce");
    check(second.meetsDifficulty(second.hash), "Parallel result does not meet difficulty");
    check(chain.appendBlock(second) && chain.validateChain(), "Parallel append failed");

    auto copy = chain.blocks();
    copy[1].data = "Changed";
    check(!Blockchain::validateChain(copy), "Missed tampered middle block");

    copy = chain.blocks();
    copy[0].hash[0] = 'x';
    check(!Blockchain::validateChain(copy), "Missed tampered genesis");

    check(!Blockchain::validateChain({}), "Accepted empty chain");
    check(chain.validateChain(), "Original chain changed");
}

void testRejection() {
    Blockchain chain;
    const auto valid = SequentialMiner{}.mine(chain.createCandidate("Loan", 100));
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
    bad.data += '!';
    expectRejected(chain, bad);

    bad = valid;
    bad.hash = std::string(64, '0');
    expectRejected(chain, bad);

    bad = valid;
    bad.hash = "abc";
    expectRejected(chain, bad);

    // Difficulty 64 is a valid difficulty value (hasValidDifficulty), but a block
    // whose difficulty doesn't match the chain's next difficulty must be rejected
    check(Block(0, 0, "x", "0", 64).hasValidDifficulty(),
          "Difficulty 64 should be considered valid");
    bad = valid;
    bad.difficulty = 64;
    bad.hash = bad.calculateHash();
    expectRejected(chain, bad);

    for (const std::uint8_t difficulty : {std::uint8_t{65}, std::numeric_limits<std::uint8_t>::max()}) {
        bad.difficulty = difficulty;
        bad.hash = bad.calculateHash();
        expectRejected(chain, bad);
        try {
            (void)SequentialMiner{}.mine(bad);
            check(false, "Mined invalid difficulty");
        } catch (const std::invalid_argument&) {}
    }
}

void testMinerFactory() {
    try {
        (void)MinerFactory::create(Mode::Threads, 0, 0, 1);
        check(false, "Accepted zero workers");
    } catch (const std::invalid_argument&) {}

    try {
        (void)MinerFactory::create(Mode::Sequential, 0, 0, 1);
        check(false, "Accepted zero workers for sequential mode");
    } catch (const std::invalid_argument&) {}

    auto mpi = MinerFactory::create(Mode::MPI, 1, 0, 1);
    check(dynamic_cast<MPIMiner*>(mpi.get()) != nullptr,
          "Factory did not create the MPI strategy");

    // Sequential mode ignores workerCount (it's always 1 internally)
    auto seq = MinerFactory::create(Mode::Sequential, 1, 0, 1);
    check(dynamic_cast<SequentialMiner*>(seq.get()) != nullptr,
          "Sequential factory returned wrong type");

    auto thr = MinerFactory::create(Mode::Threads, 2, 0, 1);
    check(dynamic_cast<ThreadedMiner*>(thr.get()) != nullptr,
          "Threads factory returned wrong type");
}

void testConfig() {
    // Defaults: sequential, difficulty 3, 2 blocks, 1 worker
    {
        Argv args({"prog"});
        const Config cfg = parseConfig(args.argc(), args.argv.data());
        check(cfg.mode == Mode::Sequential, "Default mode should be sequential");
        check(cfg.initialDifficulty == 3, "Default difficulty should be 3");
        check(cfg.blockCount == 2, "Default block count should be 2");
        check(cfg.workerCount == 1, "Default worker count should be 1");
        check(!cfg.workerCountExplicit, "Default should not mark worker count explicit");
    }

    // Sequential with an explicit worker count → rejected
    {
        Argv args({"prog", "sequential", "3", "5", "8"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted worker count for sequential mode");
        } catch (const std::invalid_argument&) {}
    }

    // Threads with default worker count → hardware_concurrency, not explicit
    {
        Argv args({"prog", "threads"});
        const Config cfg = parseConfig(args.argc(), args.argv.data());
        check(cfg.mode == Mode::Threads, "Wrong mode parsed");
        check(cfg.workerCount >= 1, "Default worker count not set");
        check(!cfg.workerCountExplicit, "Explicit flag wrongly set");
    }

    // Threads with explicit worker count → honored
    {
        Argv args({"prog", "threads", "2", "3", "7"});
        const Config cfg = parseConfig(args.argc(), args.argv.data());
        check(cfg.mode == Mode::Threads, "Wrong mode parsed");
        check(cfg.initialDifficulty == 2, "Wrong difficulty");
        check(cfg.blockCount == 3, "Wrong block count");
        check(cfg.workerCount == 7, "Wrong worker count");
        check(cfg.workerCountExplicit, "Explicit flag not set");
    }

    // MPI mode parses
    {
        Argv args({"prog", "mpi", "4", "2"});
        const Config cfg = parseConfig(args.argc(), args.argv.data());
        check(cfg.mode == Mode::MPI, "Wrong mode parsed");
        check(cfg.workerCount >= 1, "MPI default worker count not set");
        check(!cfg.workerCountExplicit, "Explicit flag set");
    }

    // Unknown mode → rejected
    {
        Argv args({"prog", "gpu"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted unknown mode");
        } catch (const std::invalid_argument&) {}
    }

    // Too many arguments → rejected
    {
        Argv args({"prog", "threads", "3", "5", "8", "9"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted too many arguments");
        } catch (const std::invalid_argument&) {}
    }

    // Difficulty out of range → rejected
    {
        Argv args({"prog", "threads", "65"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted difficulty above 64");
        } catch (const std::invalid_argument&) {}
    }

    // Zero block count → rejected
    {
        Argv args({"prog", "threads", "3", "0"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted zero block count");
        } catch (const std::invalid_argument&) {}
    }
}

void mineAdjustmentWindow(Blockchain& chain, std::int64_t elapsedSeconds) {
    for (std::size_t i = 0; i < Blockchain::difficultyAdjustmentInterval; ++i) {
        const auto timestamp = 1000 + elapsedSeconds * static_cast<std::int64_t>(i)
            / static_cast<std::int64_t>(Blockchain::difficultyAdjustmentInterval - 1);
        const auto candidate = chain.createCandidate("Adjustment window", timestamp);
        const auto block = SequentialMiner{}.mine(candidate);
        check(chain.appendBlock(block), "Failed to append adjustment-window block");
    }
}

void testAdaptiveDifficulty() {
    struct AdjustmentCase {
        std::int64_t elapsedSeconds;
        std::uint8_t initialDifficulty;
        std::uint8_t expectedDifficulty;
    };
    const AdjustmentCase cases[] = {
        {49, 1, 2},
        {50, 1, 1},
        {200, 2, 2},
        {201, 2, 1},
        {201, 0, 0},
    };

    for (const auto& testCase : cases) {
        Blockchain chain(testCase.initialDifficulty);
        mineAdjustmentWindow(chain, testCase.elapsedSeconds);

        const auto candidate = chain.createCandidate("Adjusted block", 2000);
        check(candidate.difficulty == testCase.expectedDifficulty, "Incorrect adaptive difficulty");

        auto wrongDifficulty = candidate;
        wrongDifficulty.difficulty = static_cast<std::uint8_t>(
            candidate.difficulty == 0 ? 1 : candidate.difficulty - 1);
        wrongDifficulty.hash = wrongDifficulty.calculateHash();
        check(!chain.appendBlock(wrongDifficulty), "Accepted block with incorrect adaptive difficulty");

        const auto block = SequentialMiner{}.mine(candidate);
        check(chain.appendBlock(block) && chain.validateChain(), "Adaptive block failed chain validation");

        auto tamperedChain = chain.blocks();
        tamperedChain.back().difficulty = wrongDifficulty.difficulty;
        tamperedChain.back().hash = tamperedChain.back().calculateHash();
        check(!Blockchain::validateChain(tamperedChain), "Missed tampered adaptive difficulty");
    }

    // Second window: difficulty should hold at 2 until the next boundary, then move to 3
    Blockchain chain(1);
    mineAdjustmentWindow(chain, 49);
    const auto secondWindowStart = SequentialMiner{}.mine(chain.createCandidate("Second window start", 1050));
    check(secondWindowStart.difficulty == 2 && chain.appendBlock(secondWindowStart),
          "First difficulty adjustment was not applied");

    for (std::size_t i = 1; i < Blockchain::difficultyAdjustmentInterval; ++i) {
        const auto timestamp = 1050 + 49 * static_cast<std::int64_t>(i)
            / static_cast<std::int64_t>(Blockchain::difficultyAdjustmentInterval - 1);
        const auto block = SequentialMiner{}.mine(chain.createCandidate("Second adjustment window", timestamp));
        check(block.difficulty == 2 && chain.appendBlock(block),
              "Difficulty changed outside adjustment boundary");
    }
    check(chain.createCandidate("Third difficulty", 1200).difficulty == 3,
          "Difficulty did not adjust at the next interval");

    // Initial difficulty out of range
    try {
        Blockchain invalidDifficulty(65);
        check(false, "Accepted initial difficulty above 64");
    } catch (const std::invalid_argument&) {}
}

} // namespace

int main() {
    try {
        testMining();
        testRejection();
        testMinerFactory();
        testConfig();
        testAdaptiveDifficulty();
        testBlockSerialization();
        std::cout << "All blockchain checks passed!\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}