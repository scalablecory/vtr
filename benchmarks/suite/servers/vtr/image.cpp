// The shop as a program that needs no operating system: an image for a PC with an Intel network
// card. image.py starts it in QEMU, with the words that the shop on Linux is given.
#include <cstdint>
#include <exception>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net_config/watched_board.hpp>
#include <vtr/platform/multicore_board.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>

#include "counted_board.hpp"
#include "image_shop.hpp"
#include "pc_board.hpp"

namespace {

using namespace vtr;

// The PC's own clock, which tells whole seconds.
class pc_clock {
public:
  explicit pc_clock(exec::executor& loop) noexcept : loop_(&loop) {}

  // Waits for the next second: else it is late by up to one, and what expired still counts. Throws:
  // state_conflict (not_found) when the PC has no clock, or one that stands still.
  task<void> learn() {
    const std::uint64_t first = seconds();
    const time::instant asked = loop_->now();
    std::uint64_t next = first;
    while (next == first) {
      if (loop_->now() - asked > time::seconds(2))
        raise<state_conflict>(errc::not_found);
      (void)co_await loop_->sleep_for(time::milliseconds(1));
      next = seconds();
    }
    begun_ = loop_->now();
    began_ms_ = next * 1000;
  }
  [[nodiscard]] std::uint64_t unix_ms() const noexcept {
    return began_ms_ + static_cast<std::uint64_t>((loop_->now() - begun_).ns / 1'000'000);
  }

private:
  static std::uint64_t seconds() {
    const auto read = platform::rtc_seconds();
    if (!read)
      raise<state_conflict>(errc::not_found);
    return static_cast<std::uint64_t>(*read);
  }

  exec::executor* loop_;
  time::instant begun_;
  std::uint64_t began_ms_ = 0;
};

void print_line(std::string_view line) {
  platform::write(line.data(), line.size());
  platform::write("\n");
}

} // namespace

int vtr::platform::app_main() noexcept try {
  using board = pc_board<e1000::e1000e_chip, platform::mmio_again>;
  static shop::counted_board<net::watched_board<platform::multicore<board>>> pc;
  static pc_clock clock(pc.loop());
  return shop::run_image(pc, clock, &print_line);
} catch (const std::exception& e) {
  return shop::failed(&print_line, e.what());
}
