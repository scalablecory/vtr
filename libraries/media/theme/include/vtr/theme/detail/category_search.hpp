// How categories.hpp and a theme choose the hues of a set.
#pragma once

#include <cstddef>
#include <span>

#include <vtr/theme/category_options.hpp>
#include <vtr/theme/harmony.hpp>
#include <vtr/theme/hex.hpp>

namespace vtr::theme::detail {

constexpr double hue_distance(double a, double b) noexcept {
  const double off = fmath::fabs(a - b);
  constexpr double most_turned = 360e6; // beyond it, or not a number, there is no hue
  if (!(off < most_turned))
    return 0;
  const double d = off - 360.0 * static_cast<int>(off / 360);
  return d > 180 ? 360 - d : d;
}

// How far each member of a set is from a color it keeps clear of, in Oklab to the visions that
// the set is checked with; the search aims at a little more, for the rounding to 8 bits.
inline constexpr double kept_clear = 0.05, kept_clear_with_room = 0.053;

// How many of the visions a set keeps clear for, of `avoided` colors: every one for a single
// color, and normal vision for more, since four statuses leave a color-blind reader no four
// colors beside them. A remark says when a member could be taken for one of them.
constexpr int clear_kinds(const category_options& options, int count, int avoided) noexcept {
  return options.for_everyone(count) && avoided <= 1 ? sights::kinds : 1;
}

// How a set is shown in one mode: its options with nothing left open, and the colors, as they
// are in that mode, to keep clear of.
struct category_look {
  category_options options{};
  std::span<const hex> avoid{};
};

// The search for a set that is shown in one look, or in two that share its hues: a member is
// one candidate, a hue and a place among the lightnesses, and each look has a color for it.
// The distance of two candidates is that in the look, and to the vision, that tells them
// apart worst. Exhaustive over single exchanges, not over sets.
class category_search {
public:
  static constexpr int candidates = 72, most_looks = 2;

  // `looks` have one stagger and one first hue. Chooses `count` candidates, at most all.
  constexpr category_search(int count, std::span<const category_look> looks) noexcept
      : looks_(static_cast<int>(looks.size())),
        hues_(looks[0].options.stagger == 0 ? candidates : candidates / 3) {
    for (int i = 0; i < looks_; ++i) {
      const category_look& look = looks[static_cast<std::size_t>(i)];
      lay_out(i, look.options);
      for (const hex other : look.avoid)
        keep_clear(i, other, look.options,
                   clear_kinds(look.options, count, static_cast<int>(look.avoid.size())));
    }
    weigh(count);
    choose(count);
  }

  // The color of a chosen member in a look.
  [[nodiscard]] constexpr hex color_of(int look, int member) const noexcept {
    return fitted(value_[look][chosen_[member]]);
  }

private:
  // The wheel of one look at one lightness, or at three.
  constexpr void lay_out(int look, const category_options& options) noexcept {
    tone* const value = value_[look];
    const double step = 360.0 / hues_;
    const double rise[3] = {0, -options.stagger, options.stagger};
    // One chroma for all, the most that the weakest hue has. But blue-green has so little when
    // it is dark that the others would turn dull for it: it may fall short by a quarter.
    double most[candidates]{}, chroma = options.chroma;
    for (int i = 0; i < candidates; ++i) {
      value[i] = {options.lightness + rise[i / hues_], 0, options.first_hue + (i % hues_) * step};
      most[i] = color::max_chroma<color::srgb>(value[i][0], value[i][2], options.chroma);
      if (most[i] < chroma)
        chroma = most[i];
      // Yellow and orange turn to olive and brown when they are the darker ones of a set.
      constexpr double muddy = 85, reach = 45;
      if (rise[i / hues_] < 0 && hue_distance(value[i][2], muddy) < reach)
        barred_[i] = true;
    }
    if (constexpr double shortfall = 0.75; chroma < options.chroma)
      chroma = chroma / shortfall < options.chroma ? chroma / shortfall : options.chroma;
    for (int i = 0; i < candidates; ++i) {
      value[i][1] = most[i] < chroma ? most[i] : chroma;
      const sights each(color::convert<color::srgb_linear>(value[i]));
      for (int who = 0; who < sights::kinds; ++who)
        for (int k = 0; k < 3; ++k)
          seen_[i][3 * (sights::kinds * look + who) + k] =
              each.by[who].c[static_cast<std::size_t>(k)];
    }
  }

  // Bars what is near a color in its hue, or in all to one of the first `kinds` visions.
  constexpr void keep_clear(int look, hex other, const category_options& options,
                            int kinds) noexcept {
    const tone there = tone_of(other);
    const sights seen(other);
    for (int i = 0; i < candidates; ++i) {
      if (there[1] > 0 && hue_distance(there[2], value_[look][i][2]) < options.clear_of)
        barred_[i] = true;
      for (int who = 0; who < kinds && !barred_[i]; ++who) {
        const double* const here = seen_[i] + 3 * (sights::kinds * look + who);
        const double x = here[0] - seen.by[who].c[0], y = here[1] - seen.by[who].c[1],
                     z = here[2] - seen.by[who].c[2];
        if (x * x + y * y + z * z < kept_clear_with_room * kept_clear_with_room)
          barred_[i] = true;
      }
    }
  }

  // Two hues nearer than `kept` count as less apart than they are, so that a set does not
  // become three olives and a blue for the sake of the visions that see it best.
  constexpr void weigh(int count) noexcept {
    constexpr double part_of_even = 0.65, most_kept = 45;
    const double even = part_of_even * 360 / count;
    const double kept = even < most_kept ? even : most_kept;
    for (int i = 0; i < hues_; ++i) {
      const double turn = hue_distance(i * 360.0 / hues_, 0);
      weight_[i] = turn < kept ? turn * turn / (kept * kept) : 1.0;
    }
  }

  // Squared, in Oklab; 0 to a barred one.
  constexpr float apart(int i, int j) const noexcept {
    const int between = i % hues_ - j % hues_;
    const double weight = weight_[between < 0 ? -between : between];
    if (barred_[i] || barred_[j] || weight == 0)
      return 0;
    double least = 4;
    for (int at = 0; at < 3 * sights::kinds * looks_; at += 3) {
      const double x = seen_[i][at] - seen_[j][at], y = seen_[i][at + 1] - seen_[j][at + 1],
                   z = seen_[i][at + 2] - seen_[j][at + 2];
      if (const double sum = x * x + y * y + z * z; sum < least)
        least = sum;
    }
    return static_cast<float>(least * weight);
  }

  // The first has the first hue that is allowed. Each next one is the farthest from those
  // before it; two more rounds then move each to the best place the others leave.
  constexpr void choose(int count) noexcept {
    int first = 0;
    while (first < candidates - 1 && barred_[first])
      ++first;
    settle(0, first);
    for (int k = 1; k < count; ++k)
      settle(k, best_for(k, k));
    constexpr int rounds = 2;
    for (int round = 0; round < rounds; ++round)
      for (int k = 1; k < count; ++k)
        if (const int better = best_for(k, count); better != chosen_[k])
          settle(k, better);
  }
  constexpr void settle(int member, int which) noexcept {
    chosen_[member] = which;
    for (int i = 0; i < candidates; ++i)
      from_[member][i] = apart(which, i);
  }
  // The best candidate for a member, given the other `among` members.
  constexpr int best_for(int member, int among) const noexcept {
    float best = -1;
    int which = 0;
    for (int i = 0; i < candidates; ++i) {
      float least = barred_[i] ? 0.0f : 4.0f;
      for (int other = 0; other < among && least > best; ++other)
        if (other != member && from_[other][i] < least)
          least = from_[other][i];
      if (least > best)
        best = least, which = i;
    }
    return which;
  }

  int looks_;
  int hues_;                                                  // on the wheel of one lightness
  tone value_[most_looks][candidates]{};                      // the color of each in each look
  bool barred_[candidates]{};                                 // near a color to avoid, or unclean
  double weight_[candidates]{};                               // by the places between two hues
  double seen_[candidates][3 * sights::kinds * most_looks]{}; // Oklab, for each look and vision
  int chosen_[candidates]{};
  // From each member to every candidate. `settle` writes a row before anything reads it; it is
  // not cleared, which would be much of the compiler's work on a small set.
  float from_[candidates][candidates];
};

// The options with their lightness moved, no further than it takes, to where the whole set has
// the contrasts. All move together: moved one by one, two could become one.
constexpr category_options readable_on(category_options options,
                                       const needed_contrasts& grounds) noexcept {
  const double end = grounds.roomier_end();
  const double edge = end == 0 ? options.stagger : -options.stagger; // towards the grounds
  constexpr int hues = 24;
  int last = 0; // the hue that failed last: the next lightness most likely fails there too
  const auto enough = [&](double lightness) {
    constexpr double margin = 1.015; // for the rounding to 8 bits
    for (int i = 0; i < hues; ++i) {
      const int now = (last + i) % hues;
      tone shown{lightness + edge, 0, now * 360.0 / hues};
      shown[1] = color::max_chroma<color::srgb>(shown[0], shown[2], options.chroma);
      if (!grounds.met_by(color::luminance(shown), margin)) {
        last = now;
        return false;
      }
    }
    return true;
  };
  if (enough(options.lightness))
    return options;
  double fails = options.lightness, holds = end == 0 ? options.stagger : 1 - options.stagger;
  constexpr int halvings = 7;
  for (int i = 0; i < halvings; ++i) {
    const double middle = (fails + holds) / 2;
    (enough(middle) ? holds : fails) = middle;
  }
  options.lightness = holds;
  return options;
}

} // namespace vtr::theme::detail
