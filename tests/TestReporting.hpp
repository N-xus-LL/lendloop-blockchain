#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <ostream>
#include <string>
#include <string_view>
#include <thread>

namespace test_reporting {

inline std::string formatTestLine(
    const std::string_view testName,
    const std::string_view status,
    const std::size_t outputLength,
    const std::size_t longestName,
    const std::string_view leaderFill = {}
) {
    std::string line = "• ";
    line.append(testName);
    line += ": ";
    line.append(longestName - testName.size(), ' ');

    if (line.size() >= outputLength) {
        line.resize(outputLength);
        return line;
    }

    const std::size_t resultWidth = outputLength - line.size();
    if (status.size() > resultWidth) line.append(status.substr(0, resultWidth));
    else {
        line.append(resultWidth - status.size(), ' ');
        if (!leaderFill.empty()) {
            line.append(leaderFill);
            line += ' ';
        }
        line.append(status);
    }

    return line;
}

inline std::size_t defaultOutputLength(const std::size_t longestName) {
    constexpr std::size_t prefixLength = std::string_view("• ").size();
    constexpr std::size_t resultSeparatorLength = std::string_view(": ").size();
    constexpr std::size_t longestResultLength = std::string_view("SUCCESS").size();
    return prefixLength + longestName + resultSeparatorLength + longestResultLength;
}

class Spinner {
public:
    Spinner(std::ostream& output,
            const std::string_view testName,
            const std::size_t outputLength,
            const std::size_t longestName)
        : output_(output), testName_(testName), outputLength_(outputLength), longestName_(longestName),
          thread_([this] {
              constexpr std::array frames{"   ", ".  ", ".. ", "...", " ..", "  .", "   "};
              std::size_t frame = 0;
              while (running_.load(std::memory_order_relaxed)) {
                  output_ << '\r' << formatTestLine(testName_, frames[frame], outputLength_, longestName_)
                          << std::flush;
                  frame = (frame + 1) % frames.size();
                  std::this_thread::sleep_for(std::chrono::milliseconds(100));
              }
          }) {}

    Spinner(const Spinner&) = delete;
    Spinner& operator=(const Spinner&) = delete;

    ~Spinner() {
        stop();
    }

    void stop() {
        running_.store(false, std::memory_order_relaxed);
        if (thread_.joinable()) thread_.join();
    }

private:
    std::ostream& output_;
    std::string testName_;
    std::size_t outputLength_;
    std::size_t longestName_;
    std::atomic_bool running_{true};
    std::thread thread_;
};

} // namespace test_reporting