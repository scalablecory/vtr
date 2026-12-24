// A Raspberry Pi in a box on a mast, where nobody comes by to look at it. It has to say how
// it is, and to restart by itself when its program hangs. bcm2835_mast.cpp runs this on
// models of the chip, bcm2835_mast_pi.cpp on a Raspberry Pi 3.
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/pm.hpp>
#include <vtr/bcm2835/revision.hpp>

namespace mast {
namespace pi = vtr::bcm2835;

struct health {
  std::string_view board;
  std::uint32_t memory_mb;
  int celsius;
  bool weak_supply; // now, or earlier: the firmware remembers it
};

// Asks the Pi's own firmware. A question can wait for a second, so ask before the work.
std::expected<health, pi::firmware_error> ask(auto& firmware) {
  const auto code = firmware.board_revision();
  if (!code)
    return std::unexpected(code.error());
  const auto heat = firmware.temperature(); // in thousandths of a degree
  if (!heat)
    return std::unexpected(heat.error());
  const auto limits = firmware.throttled();
  if (!limits)
    return std::unexpected(limits.error());
  const pi::board_revision board = pi::decode_revision(*code);
  return health{.board = pi::board_name(board.type),
                .memory_mb = board.memory_mb,
                .celsius = static_cast<int>(*heat / 1000),
                .weak_supply = limits->under_voltage() ||
                               (limits->occurred() & pi::throttle_state::under_voltage_bit) != 0};
}

constexpr const char* reason(pi::firmware_error error) {
  if (error == pi::firmware_error::of(pi::mailbox_error::no_answer))
    return "the firmware does not answer";
  if (error == pi::firmware_error::of(pi::property_error::tag_unanswered))
    return "the firmware does not know the question";
  return "the firmware cannot be asked";
}

// Works round by round until `work` says that it is done. If a round takes longer than ten
// seconds, or `work` hangs, the chip restarts the board. After a crash it stays off.
void work_guarded(auto& power, auto&& work) {
  while (power.watchdog_start(10'000)) // milliseconds; each call begins again
    if (!work())
      break;
  power.watchdog_stop();
}

} // namespace mast
