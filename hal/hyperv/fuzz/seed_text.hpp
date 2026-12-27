// Fuzz inputs as a person writes them: 'x', then the bytes as hexadecimal text, in which all else
// (blanks, line ends) is ignored. Any other input is taken as it is.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace seed {

// Calls `run` with the bytes that the input stands for.
template <class Run>
void decode(std::span<const std::uint8_t> input, Run run) {
  if (input.empty() || input[0] != 'x') {
    run(input);
    return;
  }
  std::vector<std::uint8_t> decoded;
  int high = -1;
  for (const std::uint8_t c : input.subspan(1)) {
    const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (digit < 0)
      continue;
    if (high < 0) {
      high = digit;
    } else {
      decoded.push_back(static_cast<std::uint8_t>(high << 4 | digit));
      high = -1;
    }
  }
  run(std::span<const std::uint8_t>(decoded));
}

} // namespace seed
