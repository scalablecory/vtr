// Follows a link for as long as a program runs: starts the PHY, asks it when it is time to, says
// what changed, asks less often when the bus fails, and starts a PHY again that was gone. It
// has no clock and no task of its own: poll() takes the time, next_deadline() says when to call
// it again.
//
//   while a second has passed since the last answer, poll():
//     the PHY answers             the link as it is, or down once for a drop in between
//     `absent`                    down; looked for each second, and started when it is there
//     `bus`                       unknown, so the link stays as it was last read; asked again
//                                 after 2, 4, ... 64 seconds, as each try may take the bus's
//                                 whole time limit
//     `unsupported`, at the start the PHY cannot negotiate as asked: its link is followed as it is
//
// One bus access after another, up to about 20 for a poll that starts a PHY, 8 for the others.
#pragma once

#include <algorithm>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vtr/phy/phy.hpp>
#include <vtr/time/time.hpp>

namespace vtr::phy {

// How to follow. The defaults suit a PHY that nobody has touched.
struct follow_options {
  advertisement offer{}; // for a clause 22 PHY: what it may negotiate
  bool started = false;  // the program has started the PHY itself: only a return starts it again
  poll_backoff every{};  // how often, in seconds
};

// `Phy` is a c22_phy or a c45_phy, and is copied; its bus must outlive this object.
template <class Phy>
class link_follower {
public:
  explicit link_follower(Phy port, const follow_options& how = {}) noexcept
      : phy_(std::move(port)), how_(how), running_(how.started), link_(phy_.last()) {}

  // When next_deadline() has come, asks the PHY. The new link if it is not what it was, which is
  // `up == false` for every way to lose it.
  std::optional<link_status> poll(time::instant now) noexcept {
    if (now < due_)
      return std::nullopt;
    const link_status before = link_;
    trouble_ = ask();
    if (trouble_ == error::bus)
      how_.every.failed();
    else
      how_.every.answered();
    due_ = now + time::seconds(how_.every.interval);
    return link_ == before ? std::nullopt : std::optional(link_);
  }
  [[nodiscard]] time::instant next_deadline() const noexcept { return due_; }

  // The link as the last poll found it, and why that poll found nothing, if so.
  [[nodiscard]] const link_status& link() const noexcept { return link_; }
  [[nodiscard]] std::optional<error> trouble() const noexcept { return trouble_; }
  // How long after the last poll the next one comes.
  [[nodiscard]] std::uint32_t interval_seconds() const noexcept { return how_.every.interval; }

  // Asks ten times a second until the link is up, for a program with nothing else to do; nothing
  // if `limit` has passed. `clock` has now() and sleep_until(instant), which returns when that
  // time has come. A task writes this loop itself, with its executor's sleep.
  template <time::clock Clock>
  std::optional<link_status>
  wait_for_link(Clock& clock,
                time::duration limit) noexcept(noexcept(clock.sleep_until(time::instant{}))) {
    const time::instant end = clock.now() + limit;
    for (;;) {
      const time::instant now = clock.now();
      (void)poll(now);
      if (link_.up)
        return link_;
      if (now >= end)
        return std::nullopt;
      if (trouble_ != error::bus)
        due_ = now + time::milliseconds(100);
      (void)clock.sleep_until(std::min(due_, end));
    }
  }

private:
  // One poll: what went wrong, if anything did.
  std::optional<error> ask() noexcept {
    std::optional<error> refused;
    if (!running_) {
      if (const auto started = start(); !started) {
        if (started.error() != error::unsupported)
          return lost(started.error());
        refused = error::unsupported;
      }
      running_ = true;
    } else if (trouble_ == error::unsupported) {
      refused = trouble_;
    }
    if (const auto changed = phy_.link_changed(); !changed)
      return lost(changed.error());
    link_ = phy_.last();
    return refused;
  }
  std::expected<void, error> start() noexcept {
    if (const auto id = phy_.identify(); !id)
      return std::unexpected(id.error());
    if constexpr (requires { phy_.start_autoneg(how_.offer); })
      return phy_.start_autoneg(how_.offer);
    else if (phy_.has(mmd::an))
      return phy_.restart_autoneg();
    else
      return {}; // one speed: nothing to negotiate
  }
  error lost(error why) noexcept {
    if (why == error::absent) {
      running_ = false; // when it is back it has its defaults
      link_ = {};
    }
    return why;
  }

  Phy phy_;
  follow_options how_;
  bool running_; // started, and not gone since
  std::optional<error> trouble_;
  link_status link_;
  time::instant due_{}; // at once
};

} // namespace vtr::phy
