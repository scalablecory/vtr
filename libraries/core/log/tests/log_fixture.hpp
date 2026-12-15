// What the log tests share: a clock the test sets, an output that keeps what a console
// writes, and the message of a record as a std::string.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/log/record.hpp>
#include <vtr/log/text.hpp>
#include <vtr/time/time.hpp>

namespace log_tests {

// A clock that reads what the test set, and steps 1 ns per read when `step` is set.
struct manual_clock {
  vtr::time::instant at{};
  bool step = false;
  vtr::time::instant now() noexcept {
    const vtr::time::instant r = at;
    if (step)
      at.ns += 1;
    return r;
  }
};

// A console output that keeps everything written, and how many writes there were.
struct string_out {
  std::string* text;
  int* writes;
  void write(std::string_view s) noexcept {
    text->append(s);
    ++*writes;
  }
};

inline std::string message(const vtr::log::record& r) {
  std::array<char, 512> buf{};
  return std::string(vtr::log::format_message(r, buf));
}

} // namespace log_tests
