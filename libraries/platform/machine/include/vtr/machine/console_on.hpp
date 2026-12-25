// A console over a serial port: whole texts on a serial_line, and a line that says how much was
// lost while the far end took nothing.
//
// `Port` is serial_line's (serial_line.hpp). For one context at a time: a board whose cores
// write at once puts a lock around it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/serial_line.hpp>

namespace vtr::machine {

// A `console` (machine.hpp) on one port. A text costs a stalled port's bound at most once;
// after that it is dropped, and counted, until the port takes text again.
template <class Port>
class console_on {
public:
  constexpr explicit console_on(Port port = {}) noexcept : line_(port) {}

  // Writes `text`, '\n' as "\r\n". Before it "[44 characters lost]" on a line of its own, if
  // the port has begun to take text again since some was dropped.
  void write(std::string_view text) noexcept {
    if (const std::uint64_t lost = line_.begin()) {
      std::array<char, 20> digits; // those of the largest number
      std::size_t first = digits.size();
      for (std::uint64_t rest = lost; rest != 0; rest /= 10)
        digits[--first] = static_cast<char>('0' + rest % 10);
      put("[");
      put({digits.data() + first, digits.size() - first});
      put(" characters lost]\n");
      line_.not_told(lost); // next time, if the port has stalled on that very message
    }
    put(text);
  }

  // As `write`, for a text that matters more than the wait, a panic's: a stalled port is
  // waited for once more.
  void last_words(std::string_view text) noexcept {
    line_.try_again();
    write(text);
  }

private:
  void put(std::string_view text) noexcept {
    for (const char each : text)
      line_.put(each);
  }

  serial_line<Port> line_;
};

} // namespace vtr::machine
