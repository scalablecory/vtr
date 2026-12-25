// What the Pi writes on the UART: $PVTRC lines (design/hardware/gpsdo-hat-protocol.md) out
// of a stream of bytes that holds anything else besides, such as the text of the Pi's own
// boot.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include <vtr/hatproto/text.hpp>

namespace vtr::gpsdo_hat {

// The lines that begin with '$', in the bytes as they come. A line longer than a sentence
// can be is dropped, and so is one that another '$' cuts short.
class command_lines {
public:
  // Calls line(std::string_view) for each whole line, without its CR LF. The view lasts
  // until the call returns.
  template <class Line>
  void feed(std::span<const std::uint8_t> bytes, Line&& line) noexcept {
    for (const std::uint8_t byte : bytes) {
      const char c = static_cast<char>(byte);
      if (c == '$') {
        in_line_ = true;
        size_ = 0;
      }
      if (!in_line_)
        continue;
      if (c == '\r' || c == '\n') {
        in_line_ = false;
        line(std::string_view(text_.data(), size_));
      } else if (size_ == text_.size()) {
        in_line_ = false;
      } else {
        text_[size_++] = c;
      }
    }
  }

private:
  std::array<char, hatproto::max_sentence - 2> text_{}; // CR LF is not kept
  std::size_t size_ = 0;
  bool in_line_ = false;
};

// Whether the line is an answer of the HAT's own that came back (a terminal that echoes).
// To answer it would be to answer for ever.
constexpr bool is_answer(const hatproto::command& line) noexcept {
  return line.arg_count > 0 && (line.args[0] == "OK" || line.args[0] == "ERR");
}

// Why a command was not done, as the answer after ERR says it.
namespace refusal {
inline constexpr std::string_view unknown = "unknown command";
inline constexpr std::string_view argument = "bad argument";
inline constexpr std::string_view not_yet = "this firmware cannot do it yet";
} // namespace refusal

} // namespace vtr::gpsdo_hat
