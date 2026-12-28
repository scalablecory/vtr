// Why a Pico 2 did not start, in words, and as a number of blinks for a board without a screen
// (decision 0276).
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::pico2 {

// What computer::start() throws, in the order in which it can happen. The number of each is what
// the board's lamp blinks after a panic (panic_lamp.hpp).
//
// The first three come before the crystal's clock runs, when a serial port has the wrong speed:
// their texts cannot be read at the other end of a wire, and the blinks are all there is.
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

[[noreturn, gnu::cold, gnu::noinline]] inline void refuse(start_error why) {
  blinks = static_cast<std::uint8_t>(why);
  vtr::raise<vtr::io_failure>(why);
}
} // namespace detail

} // namespace vtr::pico2
