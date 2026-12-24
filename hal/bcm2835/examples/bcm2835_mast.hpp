// A Raspberry Pi in a box on a mast, where nobody comes by to look at it. It has to say how
// it is, and to restart by itself when its program hangs. bcm2835_mast.cpp runs this on
// models of the chip, bcm2835_mast_pi.cpp on a Raspberry Pi 3.
#pragma once

#include <cstdint>
#include <optional>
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
  bool weak_supply; // now, or at any time since the board was switched on
};

// Asks the Pi's own firmware. Each question can wait for a second, so ask before the work.
std::optional<health> ask(auto& firmware) {
  const auto code = firmware.board_revision();
  const auto heat = firmware.temperature(); // in thousandths of a degree
  const auto limits = firmware.throttled();
  if (!code || !heat || !limits)
    return std::nullopt;
  const pi::board_revision board = pi::decode_revision(*code);
  return health{.board = pi::board_name(board.type),
                .memory_mb = board.memory_mb,
                .celsius = static_cast<int>(*heat / 1000),
                .weak_supply = limits->under_voltage() ||
                               (limits->occurred() & pi::throttle_state::under_voltage_bit) != 0};
}

// Works round by round until `work` says that it is done. If a round takes longer than ten
// seconds, the chip restarts the board, whatever the program does.
void work_guarded(auto& power, auto&& work) {
  do
    power.watchdog_start(10'000);
  while (work());
  power.watchdog_stop();
}

} // namespace mast
