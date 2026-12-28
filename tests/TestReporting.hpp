#pragma once

#include <cstddef>
#include <string>
#include <string_view>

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

} // namespace test_reporting