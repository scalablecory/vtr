// Finds the rate at which a server uses a wanted share of its processors: short looks at one rate
// after another, each nearer. It ends when one look had the share, nearly, and another one lies on
// the other side of it: the rate is read off the line between them. One side alone would not do.
// The looks come down from a full server, so the first that is near enough is over the share, and
// for a server that computes without requests too, a little over in its share is a lot in its rate.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/core/panic.hpp>

namespace load {

class share_search {
public:
  enum class state : std::uint8_t {
    full_again, // the full server had too small a share; once can be another program's doing
    looking,
    found,
    too_little, // the server does not get to the share, whatever is asked of it
    too_much,   // it uses more than that with hardly a request
    unsettled,  // most_looks were not enough; rate() is the best guess from the nearest
  };
  static constexpr int most_looks = 14;
  // How far the last look may be from the share, of all the server's processors.
  [[nodiscard]] static constexpr double near_enough(double wanted) noexcept {
    return std::clamp(0.04 * wanted, 0.005, 0.02);
  }

  // Shares are from 0 to 1. Without a set rate the server did `full_rate` requests a second and
  // used `full_share`.
  share_search(double wanted, double full_rate, double full_share) noexcept : wanted_(wanted) {
    VTR_ASSERT(wanted > 0 && wanted < 1 && full_rate > 0);
    begin(full_rate, full_share, state::full_again);
  }

  [[nodiscard]] state now() const noexcept { return state_; }
  // While looking, the rate to look at next; when found, the one that has the share.
  [[nodiscard]] double rate() const noexcept { return rate_; }

  // In state full_again: another look without a set rate.
  void looked_full(double full_rate, double full_share) noexcept {
    VTR_ASSERT(state_ == state::full_again);
    begin(full_rate, full_share, state::too_little);
  }

  // The server used `share` at rate(); `held` when it did as many requests as were asked.
  void looked(double share, bool held) noexcept {
    VTR_ASSERT(state_ == state::looking);
    ++looks_;
    if (!held && share < wanted_) {
      // Once can be another program's doing: look at the same rate again.
      if (std::exchange(fell_behind_, true) || looks_ == most_looks)
        state_ = state::too_little;
      return;
    }
    fell_behind_ = false;
    const point here{rate_, share};
    if (!nearest_ || std::abs(share - wanted_) <= std::abs(nearest_->share - wanted_))
      nearest_ = here;
    std::optional<point>& side = share < wanted_ ? under_ : over_;
    std::optional<point>& other = share < wanted_ ? over_ : under_;
    const std::optional<point> before = std::exchange(side, here);
    // More requests with a smaller share: the server has changed since (code that is compiled
    // while it runs), so the older of the two says nothing any more.
    if (other && (other->rate - rate_) * (other->share - share) <= 0)
      other.reset();
    const bool under = share < wanted_;
    on_one_side_ = looks_ > 1 && under == was_under_ ? on_one_side_ + 1 : 1;
    was_under_ = under;
    const double near = near_enough(wanted_);
    const double off = std::abs(share - wanted_);
    const double other_off = other ? std::abs(other->share - wanted_) : 1;
    const bool is_near = off <= near;
    // One is near and the other not far. Over a short way any curve is a line.
    if (std::min(off, other_off) <= near && std::max(off, other_off) <= 3 * near) {
      state_ = state::found;
      rate_ = between(here, *other, wanted_);
      return;
    }
    const double next = is_near ? across(here, other)
                        : other ? inside(here, *other)
                                : onward(here, before);
    if (next < 1) {
      state_ = state::too_much;
      return;
    }
    if (looks_ == most_looks) {
      state_ = state::unsettled;
      rate_ = under_ && over_ ? between(*under_, *over_, wanted_) : nearest_->rate;
      return;
    }
    rate_ = next;
  }

private:
  struct point {
    double rate, share;
  };

  void begin(double full_rate, double full_share, state when_too_small) noexcept {
    state_ = full_share < wanted_ - near_enough(wanted_) ? when_too_small : state::looking;
    rate_ = full_rate * wanted_ / std::max(full_share, wanted_);
  }

  // Where the line through both has this share.
  [[nodiscard]] static double between(point a, point b, double share) noexcept {
    return a.rate + (b.rate - a.rate) * (share - a.share) / (b.share - a.share);
  }
  // From a look that is near, to the other side of the share: twice as far beyond it as a look
  // may be, by the line to a look there, else as if the share went with the rate.
  [[nodiscard]] double across(point from, const std::optional<point>& other) const noexcept {
    const double aim = wanted_ + (from.share < wanted_ ? 2 : -2) * near_enough(wanted_);
    return other ? between(from, *other, aim) : from.rate * aim / from.share;
  }
  // The share lies between these two looks. For a bent curve the line through them falls on the
  // same side again and again: then half-way. When that does not help either, the other look may
  // be from before the server changed: look there again.
  [[nodiscard]] double inside(point here, point other) const noexcept {
    if (on_one_side_ > 3)
      return other.rate;
    if (on_one_side_ > 1)
      return (here.rate + other.rate) / 2;
    return between(here, other, wanted_);
  }
  // From the last one or two looks, both on one side: by the line through them, else as if the
  // share went with the rate. Not more than so far, as looks are not exact.
  [[nodiscard]] double onward(point from, const std::optional<point>& before) const noexcept {
    double next = from.rate * wanted_ / std::max(from.share, 1e-6);
    if (before && std::abs(before->rate - from.rate) > 0.05 * from.rate &&
        (before->rate - from.rate) * (before->share - from.share) > 0)
      next = between(from, *before, wanted_);
    return std::clamp(next, 0.1 * from.rate, 4.0 * from.rate);
  }

  double wanted_;
  double rate_ = 0;
  std::optional<point> under_, over_; // the last look on each side of the share
  std::optional<point> nearest_;
  int looks_ = 0;
  int on_one_side_ = 0;      // so many of the last looks, of those that count,
  bool was_under_ = false;   // were on this side of the share
  bool fell_behind_ = false; // the last look's rate was not held, at too small a share
  state state_ = state::looking;
};

} // namespace load
