// What the needs of a rule ask of one color, given the colors they name, and the nearest shade
// that has all of it. A theme's compiler does this for some twenty roles, so what the shades
// are compared with is worked out once and the cheap questions come first.
#pragma once

#include <cstddef>
#include <span>

#include <vtr/theme/harmony.hpp>
#include <vtr/theme/hex.hpp>
#include <vtr/theme/rule.hpp>

namespace vtr::theme::detail {

// How far a fill must be from what it lies on, in Oklab. One that is nearly grey needs more
// than `asked`, or it looks switched off.
template <class Color>
constexpr double needed_difference(double asked, const Color& fill) noexcept {
  constexpr double grey = 0.05, for_grey = 0.5; // of chroma; of difference, at none
  const double chroma = tone_of(fill)[1];
  return asked > 0 && chroma < grey ? for_grey + (asked - for_grey) * chroma / grey : asked;
}

// The spans given to `add` must outlive the object. What apart_from asks holds on a screen
// that has the color, and with two `Screens` on one that cuts it to sRGB, too.
template <class Color, int Screens = 1>
class demands {
public:
  constexpr demands(const Color& start, level wanted, mode shown) noexcept
      : start_(start), wanted_(wanted), shown_(shown) {}

  // One need, at least one color of which is `named`. At most as many as a rule has.
  constexpr void add(const need& each, std::span<const Color> named) noexcept {
    if (each.what == need::kind::apart) {
      others_[apart_] = {seen(named.front()), named.subspan(1), each.least[0]};
      ++apart_;
      return;
    }
    ends_.add(named, 1);
    if (each.is_contrast()) {
      contrasts_.add(named, each.contrast_at(wanted_));
      marks_.add(named, each.contrast_at(wanted_));
      return;
    }
    marks_.add(named, for_marks.standard);
    grounds_[fills_++] = {named.front().template as<color::oklab>(), named.subspan(1),
                          needed_difference(each.difference_in(shown_), start_)};
  }

  // The nearest shade. A fill that has to move, because it does not stand out or no text is
  // readable on it, goes on to where a mark can be seen by everybody, when there is such a
  // shade: having moved, it may as well.
  [[nodiscard]] constexpr Color met() noexcept {
    const bool good = is_seen(start_);
    if (good && is_apart(start_))
      return start_;
    if (fills_ > 0 && !good)
      if (const Color found = nearest(true); is_seen(found, true) && is_apart(found))
        return found;
    return nearest(false);
  }

  // The nearest shade for a color that is seen well enough and was found too near another one: to
  // 1/100 of the lightness, because each shade is compared on two kinds of screen.
  [[nodiscard]] constexpr Color moved_apart() noexcept {
    return nearest_shade<7>(start_, ends_.roomier_end(), [&](const Color& value) {
      // The sight that refused the last shade refuses the next one with the least work.
      return is_apart_at(hardest_, value.template as<color::srgb_linear>()) && is_seen(value) &&
             is_apart(value);
    });
  }

  // Whether a color has all that is asked: `met` gives the best there is.
  [[nodiscard]] constexpr bool holds(const Color& value) noexcept {
    return is_seen(value) && is_apart(value);
  }
  // Takes `room` off the distances that the needs so far ask of apart_from.
  constexpr void allow(double room) noexcept {
    for (std::size_t i = 0; i < apart_; ++i)
      others_[i].least -= room;
  }

private:
  using seen = sights_on<Screens>;

  constexpr Color nearest(bool as_mark) noexcept {
    return nearest_shade(start_, ends_.roomier_end(), [&](const Color& value) {
      return is_seen(value, as_mark) && is_apart(value);
    });
  }

  // One color that is compared with every shade, worked out, and the rest of its set.
  struct ground {
    color::color<color::oklab, double> first{};
    std::span<const Color> rest{};
    double least = 0;
  };
  struct other {
    seen first{};
    std::span<const Color> rest{};
    double least = 0;
  };
  static constexpr std::size_t most = decltype(rule::needs)::most;

  // What readable_on, carries and seen_on ask; `as_mark`, with the contrast of one too.
  constexpr bool is_seen(const Color& value, bool as_mark = false) const noexcept {
    if (!(as_mark ? marks_ : contrasts_).met_by_color(value))
      return false;
    if (fills_ == 0)
      return true;
    if (!carries_text(value, for_text.at(wanted_)))
      return false;
    const auto here = value.template as<color::oklab>();
    for (std::size_t i = 0; i < fills_; ++i) {
      if (color::delta_e_ok(here, grounds_[i].first) < grounds_[i].least)
        return false;
      for (const Color& each : grounds_[i].rest)
        if (color::delta_e_ok(here, each.template as<color::oklab>()) < grounds_[i].least)
          return false;
    }
    return true;
  }
  // What apart_from asks.
  constexpr bool is_apart(const Color& value) noexcept {
    if (apart_ == 0)
      return true;
    const auto light = value.template as<color::srgb_linear>();
    for (int step = 0; step < seen::count; ++step) {
      const int at = (hardest_ + step) % seen::count;
      if (!is_apart_at(at, light)) {
        hardest_ = at;
        return false;
      }
    }
    return true;
  }
  // The same for one of the sights that a `seen` has.
  constexpr bool is_apart_at(int at,
                             const color::color<color::srgb_linear, double>& light) const noexcept {
    const int screen = at / sights::kinds;
    const vision who = sights::each[at % sights::kinds];
    const auto here = sight_on<Color>(screen, light, who);
    for (std::size_t i = 0; i < apart_; ++i) {
      if (color::delta_e_ok(here, others_[i].first.by[at]) < others_[i].least)
        return false;
      for (const Color& each : others_[i].rest)
        if (color::delta_e_ok(here, sight_on<Color>(screen, each.template as<color::srgb_linear>(),
                                                    who)) < others_[i].least)
          return false;
    }
    return true;
  }

  Color start_;
  level wanted_;
  mode shown_;
  needed_contrasts<Color> contrasts_{}, marks_{}; // as asked; with that of a mark for each ground
  needed_contrasts<Color> ends_{};                // everything named, for the end with more room
  ground grounds_[most]{};
  other others_[most]{};
  std::size_t fills_ = 0, apart_ = 0;
  int hardest_ = 0; // the sight in which the last shade was too close: the next most likely too
};

} // namespace vtr::theme::detail
