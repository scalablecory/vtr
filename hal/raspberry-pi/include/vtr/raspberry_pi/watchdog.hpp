// A Raspberry Pi that starts again when its program hangs, for a box that nobody comes by to look
// at (decision 0273):
//
//   static pi::watchdog dog(computer);
//   do
//     dog.start(seconds(10));      // each call begins again
//   while (co_await computer.time().sleep_for(seconds(2), stop));
//   dog.stop();
//
// In a task of its own it says that the program's loop still goes round. Where one task matters
// more than the others, that one calls start().
//
// It is the chip's own (bcm2835/pm.hpp), and counts while the processor does nothing at all. It
// says nothing of a crash: what a start-up does then is its own, and vtr's image switches the Pi
// off, which ends the watchdog too.
//
// QEMU's Pi starts again at once when the watchdog is started: leave it out there.
#pragma once

#include <cstdint>
#include <vtr/bcm2835/pm.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/time/time.hpp>

namespace vtr::raspberry_pi {

// The longest time that a watchdog waits: a moment less than 16 seconds.
inline constexpr time::duration watchdog_max = bcm2835::watchdog_max;

// Why a watchdog does not start.
enum class watchdog_error : std::uint8_t {
  time, // it cannot count this long, or it is no time at all
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(watchdog_error) noexcept {
  return "the watchdog can wait for more than no time and less than 16 seconds";
}
constexpr vtr::errc to_errc(watchdog_error) noexcept { return vtr::errc::invalid_argument; }
inline constexpr vtr::error_domain watchdog_error_domain{
    "raspberry-pi watchdog",
    [](std::uint16_t why) noexcept { return describe(static_cast<watchdog_error>(why)); }};
constexpr const vtr::error_domain& domain_of(watchdog_error) noexcept {
  return watchdog_error_domain;
}

// The watchdog (above). `Board` is a pi::computer or a pi::board, which outlives it. It goes on
// when this is destroyed: only stop() ends it.
template <class Board>
class watchdog {
public:
  explicit watchdog(Board& board) noexcept : board_(&board), chip_(board.at(block::power)) {}

  // The Pi starts again when `after` is over, unless this is called again before.
  // Throws: `invalid_argument` for a time above watchdog_max, or none (watchdog_error): one that
  // runs goes on as it was; and as board::check().
  void start(time::duration after) {
    (void)board_->check();
    if (!chip_.watchdog_start(after))
      vtr::raise<vtr::invalid_argument>(watchdog_error::time);
  }
  void stop() noexcept { chip_.watchdog_stop(); }
  // Until the Pi starts again; nothing when it does not run.
  [[nodiscard]] time::duration left() noexcept { return chip_.watchdog_left(); }

private:
  Board* board_;
  bcm2835::pm<typename Board::registers> chip_;
};

} // namespace vtr::raspberry_pi
