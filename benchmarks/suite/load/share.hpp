// Finds the rate at which a server uses a wanted share of its processors: short looks at one rate
// after another, each nearer. It ends when one look had the share, nearly, and another one lies on
// the other side of it: the rate is read off the line between them. One side alone would not do.
// The looks come down from a full server, so the first that is near enough is over the share, and
// for a server that computes without requests too, a little over in its share is a lot in its rate.
//
// Of such a server a look that is a point off is a rate that is a fifth off, when four fifths of
// the share are there without requests. So two more looks follow then, longer ones and further
// apart, and the rate is read off these.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/core/panic.hpp>

namespace load {

// How many connections to try next, for a server that did not get to a share and only waited: when
// each connection waits for its answer most of the time, too few of them cannot fill a processor.
// None after enough_connections, so the reason is another one. ../check_rows.py (steps_from) reckons
// with the same steps.
inline constexpr std::size_t enough_connections = 512;
[[nodiscard]] constexpr std::optional<std::size_t> more_connections(std::size_t tried) noexcept {
  if (tried >= enough_connections)
    return std::nullopt;
  return std::min(4 * tried, enough_connections);
}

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
  static constexpr int most_looks = 14; // and two longer ones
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
  // While looking: whether the next look has to be a longer one.
  [[nodiscard]] bool longer() const noexcept {
    return state_ == state::looking && found_.has_value();
  }
  // When found: which part of the rate one point (a hundredth) of the server's processors is.
  // 0.04 at a quarter of them, for a server that computes for its requests alone.
  [[nodiscard]] double rate_of_a_point() const noexcept { return 0.01 * steepness_ / wanted_; }

  // In state full_again: another look without a set rate.
  void looked_full(double full_rate, double full_share) noexcept {
    VTR_ASSERT(state_ == state::full_again);
    begin(full_rate, full_share, state::too_little);
  }

  // The server used `share` at rate(); `held` when it did as many requests as were asked.
  void looked(double share, bool held) noexcept {
    VTR_ASSERT(state_ == state::looking);
    if (longer()) {
      looked_longer({rate_, share}, held);
      return;
    }
    ++looks_;
    if (!held && share < wanted_) {
      // Once can be another program's doing: look at the same rate again. A server that was
      // clearly over the share can do it, so there more looks have to say otherwise.
      const int believed = full_.share > wanted_ + 0.05 ? 4 : 2;
      if (++fell_behind_ == believed || looks_ == most_looks)
        state_ = state::too_little;
      return;
    }
    fell_behind_ = 0;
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
      found_ = {between(here, *other, wanted_), wanted_};
      rate_ = found_->rate;
      // These two are too near each other to tell how steep the line is: the full server does.
      steepness_ = steepness(*found_, full_);
      if (steepness_ > steep)
        rate_ = apart(1);
      else
        state_ = state::found;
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
    full_ = {full_rate, full_share};
  }

  // Of a line through both looks, at the first one: how many times as large a part the rate moves
  // as the share does. 1 when both are zero together, and most_steep when the line is flat.
  [[nodiscard]] static double steepness(point at, point other) noexcept {
    const double shares = (other.share - at.share) / at.share;
    const double rates = (other.rate - at.rate) / at.rate;
    return shares * rates > 0 ? std::min(rates / shares, most_steep) : most_steep;
  }
  // The rate of a longer look, on the lower or the higher side of the one that was found. Not
  // further apart: a server without such a constant part has a bent curve there.
  [[nodiscard]] double apart(int side) const noexcept {
    const double way = 2 * near_enough(wanted_) / wanted_ * steepness_;
    return found_->rate * (1 + side * std::min(way, 0.2));
  }
  // The first of the two is the one at the higher rate. When they do not fit together, or the
  // share is far from both, the rate stays the one that was found. When both are on the same side
  // of the share, it is that of the nearer one: nobody looked further out, and for a server whose
  // share moves by itself the line went to a third of the rate.
  void looked_longer(point here, bool held) noexcept {
    if (!longer_look_ && held) {
      longer_look_ = here;
      rate_ = apart(-1);
      return;
    }
    state_ = state::found;
    rate_ = found_->rate;
    if (!held || here.share >= longer_look_->share)
      return;
    const double by_these = between(here, *longer_look_, wanted_);
    if (by_these < 0.4 * rate_ || by_these > 1.6 * rate_)
      return;
    rate_ = std::clamp(by_these, here.rate, longer_look_->rate);
    steepness_ = steepness({rate_, wanted_}, *longer_look_);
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

  static constexpr double steep = 2; // from here on the short looks are not enough
  static constexpr double most_steep = 10;

  double wanted_;
  double rate_ = 0;
  point full_{};
  std::optional<point> found_;       // by the short looks, when longer ones follow or it is done
  std::optional<point> longer_look_; // the first of the two
  double steepness_ = 1;
  std::optional<point> under_, over_; // the last look on each side of the share
  std::optional<point> nearest_;
  int looks_ = 0;
  int on_one_side_ = 0;    // so many of the last looks, of those that count,
  bool was_under_ = false; // were on this side of the share
  int fell_behind_ = 0;    // of the last looks, whose rate was not held, at too small a share
  state state_ = state::looking;
};

} // namespace load
