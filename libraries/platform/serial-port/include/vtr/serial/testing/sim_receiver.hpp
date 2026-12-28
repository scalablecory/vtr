// A UART's receiving side and the wire before it, for the tests of a program that reads lines from
// a serial::port. Not for images.
//
//   serial::port<serial::testing::sim_receiver&> port(clock, wire);   // `wire` is a sim_receiver
//   wire.sends(world, "12.5 kg\r\n");                                 // `world` is a sim::world
//
// The text takes the time that it takes on a wire: a line that a real UART gives in pieces comes in
// pieces here too, and a pause in it is one. What comes while nobody looks is arrive_together().
//
// It holds as many characters as a real one (`depth`), and loses what comes after that until
// somebody takes them. A loss, and a flaw that is not `placed`, is told as many UARTs do: when the
// characters are taken, without its place.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string_view>
#include <vtr/serial/receiver.hpp>
#include <vtr/time/time.hpp>

namespace vtr::serial::testing {

// The time of one character on the wire: a start bit, eight, and a stop bit.
[[nodiscard]] constexpr time::duration character_time(std::uint32_t baud) noexcept {
  return time::nanoseconds(10'000'000'000) / static_cast<std::int64_t>(baud);
}

// The receiver (above).
struct sim_receiver {
  std::size_t depth = 16;
  std::uint32_t rate = 115'200; // the device's too
  std::deque<character> held{};
  bool listening = false;
  bool never_empty = false;  // the UART is broken: it always has another character
  unsigned nothings = 0;     // times it said that it has none
  std::size_t gone = 0;      // characters that it had no room for
  std::deque<flaw> untold{}; // without a place

  // The device sends `text` from now on, or behind what it sends already, each character with
  // `what`. This outlives it.
  template <class World>
  void sends(World& world, std::string_view text, flaw what = flaw::none) {
    if (free_ < world.now())
      free_ = world.now();
    for (const char c : text) {
      free_ += character_time(rate);
      world.after(free_ - world.now(), [this, c, what] { arrives({c, what}); });
    }
  }
  // It all came since the last look.
  void arrive_together(std::string_view text) {
    for (const char c : text)
      arrives({c});
  }
  // A character with its flaw, or a flaw alone.
  void arrives(character what) {
    if (!what.placed) {
      untold.push_back(what.what);
    } else if (held.size() >= depth) {
      if (gone++ == told_)
        untold.push_back(flaw::lost);
    } else {
      held.push_back(what);
    }
  }
  // For exec::on_line and the like: whether the UART interrupts.
  [[nodiscard]] bool raised() const noexcept { return listening && !held.empty(); }

  // --- serial::receiver ------------------------------------------------------------------------
  [[nodiscard]] std::uint32_t baud() const noexcept { return rate; }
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
  time::instant free_{}; // when the device has sent all of it
};

} // namespace vtr::serial::testing
