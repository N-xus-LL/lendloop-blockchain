#include <cstddef>
#include <algorithm>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>
#include "BlockSerialization.hpp"
#include "Blockchain.hpp"
#include "Config.hpp"
#include "Miner.hpp"
#include "MinerFactory.hpp"
#include "Separators.hpp"
#include "TestReporting.hpp"

namespace {

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void expectRejected(Blockchain& chain, const Block& block) {
    const std::size_t size = chain.blocks().size();
    check(!chain.appendBlock(block), "Accepted invalid block");
    check(chain.blocks().size() == size, "Rejection changed chain size");
}

// Builds arguments from string literals – std::string::data() is non-const in C++17+,
// so this hands parseConfig the mutable char* it wants without manual char[] arrays
struct Args {
    std::vector<std::string> storage;
    std::vector<char*> argv;

    explicit Args(std::initializer_list<const char*> args) {
        storage.reserve(args.size());
        for (const char* a : args) storage.emplace_back(a);
        argv.reserve(storage.size());
        for (std::string& s : storage) argv.push_back(s.data());
    }

    [[nodiscard]] std::size_t argc() const { return argv.size(); }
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

    auto sequentialMiner   = MinerFactory::create(SequentialMiningSettings{});
    auto singleWorkerMiner = MinerFactory::create(ThreadedMiningSettings{1});
    auto threadedMiner     = MinerFactory::create(ThreadedMiningSettings{4});

    check(dynamic_cast<SequentialMiner*>(sequentialMiner.get()) != nullptr,
          "Factory did not create the sequential strategy");
    check(dynamic_cast<ThreadedMiner*>(threadedMiner.get()) != nullptr,
          "Factory did not create the threaded strategy");

    const Block candidate = chain.createCandidate("Borrow drill", 1700000000);
    const Block first = sequentialMiner->mine(candidate);

    check(first.hash.starts_with("00") && first.timestamp == candidate.timestamp,
          "Invalid sequential result");
    for (std::uint64_t n = 0; n < first.nonce; ++n) {
        check(!candidate.calculateHashForNonce(n).starts_with("00"), "Skipped valid nonce");
    }
    check(singleWorkerMiner->mine(candidate).nonce == first.nonce, "One worker skipped a nonce");
    check(chain.appendBlock(first), "Sequential append failed");

    const Block next = chain.createCandidate("Return drill", 1700000001);
    const Block second = threadedMiner->mine(next);

    // Threaded miner returns *some* valid nonce, not necessarily the smallest
    // What must hold: the block is internally consistent and meets difficulty
    check(second.hash.starts_with("00"), "Invalid parallel result");
    check(second.timestamp == next.timestamp, "Parallel timestamp changed");
    check(second.hash == next.calculateHashForNonce(second.nonce),
          "Parallel hash does not match its nonce");
    check(second.meetsDifficulty(second.hash), "Parallel result does not meet difficulty");
    check(chain.appendBlock(second) && chain.validateChain(), "Parallel append failed");

    std::vector<Block> copy = chain.blocks();
    copy[1].data = "Changed";
    check(!Blockchain::validateChain(copy), "Missed tampered middle block");

    copy = chain.blocks();
    copy[0].hash[0] = 'x';
    check(!Blockchain::validateChain(copy), "Missed tampered genesis");

    check(!Blockchain::validateChain({}), "Accepted empty chain");
    check(chain.validateChain(), "Original chain changed");
}

Block candidateWithNonceHashes(
    std::uint8_t difficulty,
    std::uint64_t validNonce,
    std::initializer_list<std::uint64_t> invalidNonces
) {
    for (std::uint64_t attempt = 0; attempt < 10000; ++attempt) {
        Block candidate(0, static_cast<std::int64_t>(attempt), "Nonce range", "0", difficulty);
        if (!candidate.meetsDifficulty(candidate.calculateHashForNonce(validNonce))) continue;

        bool matchesInvalidNonce = false;
        for (const std::uint64_t nonce : invalidNonces) {
            if (candidate.meetsDifficulty(candidate.calculateHashForNonce(nonce))) {
                matchesInvalidNonce = true;
                break;
            }
        }
        if (!matchesInvalidNonce) return candidate;
    }
    throw std::runtime_error("Could not construct a nonce arithmetic regression case");
}

void testNonceRangeArithmetic() {
    constexpr std::uint64_t maximumNonce = std::numeric_limits<std::uint64_t>::max();
    const Block startOverflowCandidate = candidateWithNonceHashes(1, 8, {9, 10});

    const MiningResult sequentialResult = SequentialMiner(NonceRange{10, maximumNonce, 20})
        .tryMine(startOverflowCandidate);
    check(!sequentialResult.found, "Sequential miner wrapped its nonce increment");

    const MiningResult startOverflowResult = ThreadedMiner(3, NonceRange{10, maximumNonce, maximumNonce})
        .tryMine(startOverflowCandidate);
    check(!startOverflowResult.found, "Threaded miner wrapped a worker starting nonce");

    constexpr std::uint64_t overflowingStride = maximumNonce / 2 + 6;
    const Block stepOverflowCandidate = candidateWithNonceHashes(1, 10, {0});
    const MiningResult stepOverflowResult = ThreadedMiner(2, NonceRange{0, overflowingStride, 20})
        .tryMine(stepOverflowCandidate);
    check(!stepOverflowResult.found, "Threaded miner wrapped its worker step");
}

void testRejection() {
    Blockchain chain;
    const Block valid = SequentialMiner{}.mine(chain.createCandidate("Loan", 100));
    check(valid.nonce == 0, "Difficulty zero should succeed immediately");

    Block bad = valid;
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
        (void)MinerFactory::create(ThreadedMiningSettings{0});
        check(false, "Accepted zero workers");
    } catch (const std::invalid_argument&) {}

    auto mpi = MinerFactory::create(MpiMiningSettings{1}, MPI_COMM_WORLD, MPI_COMM_WORLD, 0, 1);
    check(dynamic_cast<MPIMiner*>(mpi.get()) != nullptr,
          "Factory did not create the MPI strategy");

    auto seq = MinerFactory::create(SequentialMiningSettings{});
    check(dynamic_cast<SequentialMiner*>(seq.get()) != nullptr,
          "Sequential factory returned wrong type");

    auto thr = MinerFactory::create(ThreadedMiningSettings{2});
    check(dynamic_cast<ThreadedMiner*>(thr.get()) != nullptr,
          "Threads factory returned wrong type");
}

void testReadyGatedWorkerPool() {
    ThreadedMiner miner(12);
    const Block candidate(1, 0, "ready-gated test", "previous-hash", 0);
    std::unique_ptr<PreparedMining> session = miner.prepareMining(candidate);
    try {
        (void)session->joinWorkers();
        check(false, "A ready-gated pool joined before release");
    } catch (const std::logic_error&) {}

    session->start();
    const MiningResult result = session->joinWorkers();
    check(result.found && result.block.meetsDifficulty(result.block.calculateHash()),
          "Released worker pool failed to return a valid local proof");
}

void testConfig() {
    // Defaults: sequential, difficulty 3, 2 blocks, 1 worker
    {
        Args args({"prog"});
        const Config cfg = parseConfig(args.argc(), args.argv.data());
        check(std::holds_alternative<SequentialMiningSettings>(cfg.miningStrategy),
              "Default strategy should be sequential");
        check(cfg.initialDifficulty == 3, "Default difficulty should be 3");
        check(cfg.blockCount == 2, "Default block count should be 2");
        check(miningWorkerCount(cfg.miningStrategy) == 1, "Default worker count should be 1");
    }

    // Sequential with an explicit worker count → rejected
    {
        Args args({"prog", "sequential", "3", "5", "8"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted worker count for sequential mode");
        } catch (const std::invalid_argument&) {}
    }

    // Threads with default worker count → hardware_concurrency, not explicit
    {
        Args args({"prog", "threads"});
        const Config cfg = parseConfig(args.argc(), args.argv.data());
        check(std::holds_alternative<ThreadedMiningSettings>(cfg.miningStrategy), "Wrong strategy parsed");
        check(miningWorkerCount(cfg.miningStrategy) >= 1, "Default worker count not set");
    }

    // Threads with explicit worker count → honored
    {
        Args args({"prog", "threads", "2", "3", "7"});
        const Config cfg = parseConfig(args.argc(), args.argv.data());
        check(std::holds_alternative<ThreadedMiningSettings>(cfg.miningStrategy), "Wrong strategy parsed");
        check(cfg.initialDifficulty == 2, "Wrong difficulty");
        check(cfg.blockCount == 3, "Wrong block count");
        check(miningWorkerCount(cfg.miningStrategy) == 7, "Wrong worker count");
    }

    // MPI mode parses
    {
        Args args({"prog", "mpi", "4", "2"});
        const Config cfg = parseConfig(args.argc(), args.argv.data());
        check(std::holds_alternative<MpiMiningSettings>(cfg.miningStrategy), "Wrong strategy parsed");
        check(miningWorkerCount(cfg.miningStrategy) == MpiMiningSettings::automaticWorkers,
              "MPI worker count should remain automatic until MPI initialization");
    }

    // MPI explicit worker count remains a per-rank override
    {
        Args args({"prog", "mpi", "4", "2", "3"});
        const Config cfg = parseConfig(args.argc(), args.argv.data());
        check(miningWorkerCount(cfg.miningStrategy) == 3, "MPI worker override was not honored");
    }

    // Automatic worker allocation evenly divides local CPUs and assigns remainders deterministically
    {
        check(workersForLocalRank(8, 2, 0) == 4 && workersForLocalRank(8, 2, 1) == 4,
              "Even node worker allocation was incorrect");
        check(workersForLocalRank(10, 3, 0) == 4 &&
              workersForLocalRank(10, 3, 1) == 3 &&
              workersForLocalRank(10, 3, 2) == 3,
              "Remainder node worker allocation was incorrect");
        check(workersForLocalRank(0, 3, 1) == 1,
              "Zero logical CPU count did not fall back to one worker");
        check(workersForLocalRank(8, 0, 0) == 1 && workersForLocalRank(8, 2, 2) == 1,
              "Invalid local rank input did not fall back safely");
    }

    // Unknown mode → rejected
    {
        Args args({"prog", "gpu"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted unknown mode");
        } catch (const std::invalid_argument&) {}
    }

    // Too many arguments → rejected
    {
        Args args({"prog", "threads", "3", "5", "8", "9"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted too many arguments");
        } catch (const std::invalid_argument&) {}
    }

    // Difficulty out of range → rejected
    {
        Args args({"prog", "threads", "65"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted difficulty above 64");
        } catch (const std::invalid_argument&) {}
    }

    // Zero block count → rejected
    {
        Args args({"prog", "threads", "3", "0"});
        try {
            (void)parseConfig(args.argc(), args.argv.data());
            check(false, "Accepted zero block count");
        } catch (const std::invalid_argument&) {}
    }
}

void mineAdjustmentWindow(Blockchain& chain, std::int64_t elapsedSeconds) {
    for (std::size_t i = 0; i < Blockchain::difficultyAdjustmentInterval; ++i) {
        const std::int64_t timestamp = 1000 + elapsedSeconds * static_cast<std::int64_t>(i)
            / static_cast<std::int64_t>(Blockchain::difficultyAdjustmentInterval - 1);
        const Block candidate = chain.createCandidate("Adjustment window", timestamp);
        const Block block = SequentialMiner{}.mine(candidate);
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

    for (const AdjustmentCase& testCase : cases) {
        Blockchain chain(testCase.initialDifficulty);
        mineAdjustmentWindow(chain, testCase.elapsedSeconds);

        const Block candidate = chain.createCandidate("Adjusted block", 2000);
        check(candidate.difficulty == testCase.expectedDifficulty, "Incorrect adaptive difficulty");

        Block wrongDifficulty = candidate;
        wrongDifficulty.difficulty = static_cast<std::uint8_t>(
            candidate.difficulty == 0 ? 1 : candidate.difficulty - 1);
        wrongDifficulty.hash = wrongDifficulty.calculateHash();
        check(!chain.appendBlock(wrongDifficulty), "Accepted block with incorrect adaptive difficulty");

        const Block block = SequentialMiner{}.mine(candidate);
        check(chain.appendBlock(block) && chain.validateChain(), "Adaptive block failed chain validation");

        std::vector<Block> tamperedChain = chain.blocks();
        tamperedChain.back().difficulty = wrongDifficulty.difficulty;
        tamperedChain.back().hash = tamperedChain.back().calculateHash();
        check(!Blockchain::validateChain(tamperedChain), "Missed tampered adaptive difficulty");
    }

    // Second window: difficulty should hold at 2 until the next boundary, then move to 3
    Blockchain chain(1);
    mineAdjustmentWindow(chain, 49);
    const Block secondWindowStart = SequentialMiner{}.mine(chain.createCandidate("Second window start", 1050));
    check(secondWindowStart.difficulty == 2 && chain.appendBlock(secondWindowStart),
          "First difficulty adjustment was not applied");

    for (std::size_t i = 1; i < Blockchain::difficultyAdjustmentInterval; ++i) {
        const std::int64_t timestamp = 1050 + 49 * static_cast<std::int64_t>(i)
            / static_cast<std::int64_t>(Blockchain::difficultyAdjustmentInterval - 1);
        const Block block = SequentialMiner{}.mine(chain.createCandidate("Second adjustment window", timestamp));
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

enum class TestResult {
    Pending,
    Success,
    Failure
};

std::ostream& operator<<(std::ostream& output, const TestResult result) {
    switch (result) {
        case TestResult::Pending: return output << "PENDING";
        case TestResult::Success: return output << "SUCCESS";
        case TestResult::Failure: return output << "FAILURE";
    }
    return output;
}

struct Test {
    std::string name;
    std::function<void()> test_function;
    std::optional<std::size_t> output_length;
    TestResult result{TestResult::Pending};
    std::string failure_message;
};

std::size_t longestTestName(const std::vector<Test>& tests) {
    std::size_t longestName = 0;
    for (const Test& test : tests) longestName = std::max(longestName, test.name.size());
    return longestName;
}

void runTest(Test& test, const std::size_t defaultLength, const std::size_t longestName) {
    const std::size_t outputLength = test.output_length.value_or(defaultLength);
    test_reporting::Spinner spinner(std::cout, test.name, outputLength, longestName);

    try {
        test.test_function();
        test.result = TestResult::Success;
    } catch (const std::exception& error) {
        test.result = TestResult::Failure;
        test.failure_message = error.what();
    } catch (...) {
        test.result = TestResult::Failure;
        test.failure_message = "Unknown exception";
    }

    spinner.stop();

    std::ostringstream result;
    result << test.result;
    std::cout << '\r' << test_reporting::formatTestLine(
        test.name, result.str(), outputLength, longestName) << '\n';
    if (test.result == TestResult::Failure) std::cout << "  " << test.failure_message << '\n';
}

} // namespace

int main() {
    std::vector<Test> tests{
        {"Configuration", testConfig},
        {"Miner Factory", testMinerFactory},
        {"Ready-Gated Worker Pool", testReadyGatedWorkerPool},
        {"Nonce Range Arithmetic", testNonceRangeArithmetic},
        {"Adaptive Difficulty", testAdaptiveDifficulty},
        {"Block Rejection", testRejection},
        {"Mining", testMining},
        {"Block Serialization", testBlockSerialization},
    };

    std::cout
        << separators::separator_major << '\n'
        << "LOOPCHAIN – TESTS: CORE" << '\n'
        << separators::separator_minor << '\n';
    const std::size_t longestName = longestTestName(tests);
    const std::size_t outputLength = test_reporting::defaultOutputLength(longestName);
    for (Test& test : tests) runTest(test, outputLength, longestName);

    std::size_t passedTests = 0;
    for (const Test& test : tests)
        if (test.result == TestResult::Success) ++passedTests;

    std::cout
        << separators::separator_minor << '\n'
        << "• Tests Passed: " << passedTests << '/' << tests.size() << '\n'
        << separators::separator_major;
    return passedTests == tests.size() ? 0 : 1;
}