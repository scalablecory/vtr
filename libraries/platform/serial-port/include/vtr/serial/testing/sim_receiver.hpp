// A UART's receiving side and the wire before it, for the tests of a program that reads lines from
// a serial::port. Not for images.
//
//   serial::port<serial::testing::sim_receiver&> port(clock, wire);   // `wire` is a sim_receiver
//   wire.sends("12.5 kg\r\n");
//
// It holds as many characters as a real one (`depth`), and loses what comes after that until
// somebody takes them. A loss, and a flaw that is not `placed`, is told as many UARTs do: when the
// characters are taken, without its place. Time is the caller's: what is sent is there at once.
#pragma once

#include <cstddef>
#include <deque>
#include <optional>
#include <string_view>
#include <vtr/serial/receiver.hpp>

namespace vtr::serial::testing {

// The receiver (above).
struct sim_receiver {
  std::size_t depth = 16;
  std::deque<character> held{};
  bool listening = false;
  bool never_empty = false;  // the UART is broken: it always has another character
  unsigned nothings = 0;     // times it said that it has none
  std::size_t gone = 0;      // characters that it had no room for
  std::deque<flaw> untold{}; // without a place

  void sends(std::string_view text) {
    for (const char c : text)
      arrives({c});
  }
  // A character with its flaw, or a flaw alone.
  void arrives(character what) {
    if (!what.placed) {
      untold.push_back(what.what);
    } else if (held.size() == depth) {
      if (gone++ == told_)
        untold.push_back(flaw::lost);
    } else {
      held.push_back(what);
    }
  }
  // For exec::on_line and the like: whether the UART interrupts.
  [[nodiscard]] bool raised() const noexcept { return listening && !held.empty(); }

  // --- serial::receiver ------------------------------------------------------------------------
  void listen(bool on) noexcept { listening = on; }
  std::optional<character> take() noexcept {
    if (never_empty)
      return character{'x'};
    if (!held.empty()) {
      const character first = held.front();
      held.pop_front();
      return first;
    }
    if (!untold.empty()) {
      const flaw what = untold.front();
      untold.pop_front();
      told_ = gone;
      return character{0, what, false};
    }
    ++nothings;
    return std::nullopt;
  }

private:
  std::size_t told_ = 0; // of `gone`, those of which a loss was told
};

} // namespace vtr::serial::testing
