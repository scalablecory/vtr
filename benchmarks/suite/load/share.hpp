// Finds the rate at which a server uses a wanted share of its processors: short looks at one rate
// after another, each nearer. It keeps no more than the last look, since a server can become
// faster while it is looked at (code that is compiled while it runs).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vtr/core/panic.hpp>

namespace load {

class share_search {
public:
  enum class state : std::uint8_t {
    looking,
    found,
    too_little, // the server does not get to the share, whatever is asked of it
    too_much,   // it uses more than that with hardly a request
    unsettled,  // most_looks were not enough; rate() is that of the nearest
  };
  static constexpr double near_enough = 0.02; // of all the server's processors
  static constexpr int most_looks = 12;

  // Shares are from 0 to 1. Without a set rate the server did `full_rate` requests a second and
  // used `full_share`.
  share_search(double wanted, double full_rate, double full_share) noexcept
      : wanted_(wanted), rate_(full_rate * wanted / std::max(full_share, wanted)),
        nearest_rate_(rate_) {
    VTR_ASSERT(wanted > 0 && wanted < 1 && full_rate > 0);
    if (full_share < wanted - near_enough)
      state_ = state::too_little;
  }

  [[nodiscard]] state now() const noexcept { return state_; }
  // While looking, the rate to look at next; when found, the one that has the share.
  [[nodiscard]] double rate() const noexcept { return rate_; }

  // The server used `share` at rate(); `held` when it did as many requests as were asked.
  void looked(double share, bool held) noexcept {
    VTR_ASSERT(state_ == state::looking);
    const double off = std::abs(share - wanted_);
    if (off < nearest_off_) {
      nearest_off_ = off;
      nearest_rate_ = rate_;
    }
    if (off <= near_enough) {
      state_ = state::found;
      return;
    }
    ++looks_;
    if (!held && share < wanted_) {
      // Once can be another program's doing: look at the same rate again.
      if (std::exchange(fell_behind_, true) || looks_ == most_looks)
        state_ = state::too_little;
      return;
    }
    fell_behind_ = false;
    // The share grows with the rate, and a request costs no more at a higher rate than at a lower
    // one. So this comes nearer each time, and does not swing.
    const double next = rate_ * std::clamp(wanted_ / std::max(share, 1e-6), 0.1, 4.0);
    if (next < 1) {
      state_ = state::too_much;
      return;
    }
    if (looks_ == most_looks) {
      state_ = state::unsettled;
      rate_ = nearest_rate_;
      return;
    }
    rate_ = next;
  }

private:
  double wanted_;
  double rate_;
  double nearest_rate_;
  double nearest_off_ = 1e9;
  int looks_ = 0;
  bool fell_behind_ = false; // the last look's rate was not held, at too small a share
  state state_ = state::looking;
};

} // namespace load
