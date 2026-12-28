// Why a Pico 2 did not start, in words, and as a number of blinks for a board without a screen
// (decision 0276).
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::pico2 {

// What computer::start() throws whatever is in the list, in the order in which it can happen. The
// number of each is what the board's lamp blinks after a panic (panic_lamp.hpp). They come before
// a serial port works: the blinks are all there is. The first has not even those, since the lamp
// is on a pin.
//
// A part of the list that can fail has an error of its own, beside it, so that a program has only
// the texts of its parts. Their numbers go on from these: 7 is i2c_error's (i2c.hpp), 8
// watchdog_error's (watchdog.hpp). They are said in words too, when a `text` is in the list.
enum class start_error : std::uint8_t {
  pins = 2,
  crystal,
  clocks,
  blocks,
  timer,
};
constexpr auto errors_of(start_error) noexcept {
  return vtr::list_errors<start_error>(
      "pico2", {{start_error::pins, "the pins did not come out of their reset"},
                {start_error::crystal, "the crystal does not start"},
                {start_error::clocks, "the chip's clocks do not settle"},
                {start_error::blocks, "a part of the chip did not come out of its reset"},
                {start_error::timer, "the timer does not count"}});
}

namespace detail {
// How often the lamp blinks after a panic: 0, on and on. For start() and the panic alone.
inline constinit std::uint8_t blinks = 0;

template <class Error>
[[noreturn, gnu::cold, gnu::noinline]] void refuse(Error why) {
  blinks = static_cast<std::uint8_t>(why);
  vtr::raise<vtr::io_failure>(why);
}
} // namespace detail

} // namespace vtr::pico2
