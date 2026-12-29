// The time of day of a machine without a clock, from what a time server told it once: what a
// secure connection asks to check a certificate's dates.
//
//   const auto told = co_await ntp::ask(net, "192.0.2.123");
//   net::told_time clock(told, net.loop());
//   auto shop = co_await tls::connect(net, "shop.example", 443, {.clock = clock});
//
// It goes on by the loop's clock, a few seconds wrong after a week, which no certificate notices.
// A device that needs the time to be right asks again and makes a new one.
#pragma once

#include <cstdint>
#include <vtr/exec/executor.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// `Told` is an ntp::answer, or whatever else has the time for each moment of the loop's clock:
// `told.at(now).utc()`, with the seconds since 1970 in `posix` and 2^-64 of one in `fraction`.
template <class Told>
class told_time {
public:
  // `told` is copied; `loop` outlives this.
  told_time(const Told& told, const exec::executor& loop) noexcept : told_(told), loop_(&loop) {}

  // Milliseconds since 1970 (UTC). Before 1970 it is 0, as of a clock that was never set.
  [[nodiscard]] std::uint64_t unix_ms() const noexcept {
    const auto utc = told_.at(loop_->now()).utc();
    if (utc.posix < 0)
      return 0;
    return static_cast<std::uint64_t>(utc.posix) * 1000 +
           (utc.fraction >> 32) * 1000 / (1ull << 32);
  }

private:
  Told told_;
  const exec::executor* loop_;
};

} // namespace vtr::net
