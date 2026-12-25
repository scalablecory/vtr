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

// How far a color is from one that it keeps clear of, in Oklab: a member of a set to the
// visions of clear_kinds, another color to every vision. The search for a set aims at a little
// more, for the rounding to 8 bits.
inline constexpr double kept_clear = 0.05, kept_clear_with_room = 0.053;

// Two members of a set nearer than this in Oklab, to normal vision, are one color: a set with
// such a pair is refused. A step of 8 bits is nearly as much; what can just be told apart side
// by side is four times that.
inline constexpr double one_color = 0.005;

// How many of the visions a set keeps clear for whatever it costs, of `avoided` colors: every
// one for a single color, and normal vision for more, since with lightnesses close together four
// statuses leave a color-blind reader no four colors beside them. A set that may spread them
// (spreads) is first tried for every vision. A remark says when a member could be taken for one
// of the avoided.
constexpr int clear_kinds(const category_options& options, int count, int avoided) noexcept {
  return options.for_everyone(count) && avoided <= 1 ? sights::kinds : 1;
}
// Whether a set is first tried `wide`: with lightnesses farther apart, clear of each avoided
// color to every vision. Only a good choice is taken, or the set is as without it.
constexpr bool spreads(const category_options& asked, std::size_t avoided) noexcept {
  return asked.stagger < 0 && avoided > 1;
}

// How a set is shown in one mode: its options with nothing left open, and the colors, as they
// are in that mode, to keep clear of.
struct category_look {
  category_options options{};
  std::span<const hex> avoid{};
  bool wide = false; // clear of them to every vision
};

// What one attempt at a set chose.
struct category_choice {
  int member[72]{}; // of category_wheel's candidates
  double least = 0; // between the two most alike, in Oklab, to the visions that count
  bool good = false;
  bool ends = false; // the search: no other attempt is worth its time
};

// Every color a set could have, when it is shown in one look, or in two that share its hues: a
// candidate is a hue and a place among the lightnesses, and each look has a color for it. The
// distance of two candidates is that in the look, and to the vision, that tells them apart
// worst.
//
// An attempt starts from a first hue and is exhaustive over single exchanges, not over sets, so
// it can end short of what the set needs; another first hue then often does better. Laying out
// the wheel and each attempt are apart because a compiler limits the steps of one constant
// expression.
class category_wheel {
public:
  static constexpr int candidates = 72, most_looks = 2;

  // For a set of `count`, at most all candidates, shown in one look.
  constexpr category_wheel(int count, const category_look& look) noexcept
      : count_(count < candidates ? count : candidates), is_over_(count > candidates),
        hues_(look.options.stagger == 0 ? candidates : candidates / 3) {
    constexpr double room = 0.001; // for the rounding to 8 bits
    needed_ = look.options.least_between(count) + room;
    kinds_ = look.options.for_everyone(count) ? sights::kinds : 1;
    is_wide_ = look.wide;
    weigh();
    add(look);
  }
  // And in a second look, with the same stagger and first hue.
  [[nodiscard]] constexpr category_wheel with(const category_look& second) const noexcept {
    category_wheel out = *this;
    out.add(second);
    return out;
  }

  // Attempt `which`, from 0: the first member has the first hue asked for, then the hues next
  // to it, up and down in turn, of those that are allowed. Not good, and at a distance of 0,
  // when there are fewer.
  [[nodiscard]] constexpr category_choice attempt(int which) const noexcept {
    category_choice out;
    const int first = first_for(which);
    if (first < 0 && which > 0)
      return out;
    if (!has_enough()) {
      share(out, first < 0 ? 0 : first);
      return out;
    }
    // From each member to every candidate. `settle` writes a row before anything reads it; it
    // is not cleared, which would be much of the compiler's work on a small set.
    float from[candidates][candidates];
    const auto settle = [&](int member, int candidate) {
      out.member[member] = candidate;
      for (int i = 0; i < candidates; ++i)
        from[member][i] = apart(candidate, i);
    };
    // The best candidate for a member, given the other `among` members.
    const auto best_for = [&](int member, int among) {
      float best = -1;
      int chosen = 0;
      for (int i = 0; i < candidates; ++i) {
        float least = is_out(i) ? 0.0f : 4.0f;
        for (int other = 0; other < among && least > best; ++other)
          if (other != member && from[other][i] < least)
            least = from[other][i];
        if (least > best)
          best = least, chosen = i;
      }
      return chosen;
    };
    // Each next one is the farthest from those before it; two more rounds then move each to
    // the best place the others leave.
    settle(0, first < 0 ? 0 : first);
    for (int k = 1; k < count_; ++k)
      settle(k, best_for(k, k));
    constexpr int rounds = 2;
    for (int round = 0; round < rounds; ++round)
      for (int k = 1; k < count_; ++k)
        if (const int better = best_for(k, count_); better != out.member[k])
          settle(k, better);
    judge(out);
    return out;
  }

  // The better of two choices.
  static constexpr const category_choice& better(const category_choice& one,
                                                 const category_choice& other) noexcept {
    return other.least > one.least ? other : one;
  }

  // The first attempt that ends the search, or the best of all.
  [[nodiscard]] constexpr category_choice best_of_all() const noexcept {
    category_choice best = attempt(0);
    for (int i = 1; i < attempts() && !best.ends; ++i)
      best = better(best, attempt(i));
    return best;
  }
  // The same, and where that is crowded, the best of the roomier wheel.
  [[nodiscard]] constexpr category_choice choose() const noexcept {
    const category_choice best = best_of_all();
    return is_crowded(best) ? better(best, roomier().best_of_all()) : best;
  }

  // Whether two of a choice are nearer than half of what they should be. The colors to keep
  // clear of then leave too few hues, and a set whose members cannot be told apart is worse
  // than one that comes nearer to their hues.
  [[nodiscard]] constexpr bool is_crowded(const category_choice& of) const noexcept {
    return of.least < needed_ / 2 && !roomy_;
  }
  // The same wheel with half the degrees kept from each color to avoid. The distance to it, as
  // a color, stays.
  [[nodiscard]] constexpr category_wheel roomier() const noexcept {
    category_wheel out = *this;
    for (bool& each : out.beside_)
      each = false;
    out.roomy_ = true;
    return out;
  }

  // The color of a candidate in a look.
  template <class Color = hex>
  [[nodiscard]] constexpr Color color_of(int look, int candidate) const noexcept {
    return Color::fitted(value_[look][candidate]);
  }

  // How many attempts are worth their time: fewer for a large set, each of whose attempts takes
  // longer, and one where the colors do not suffice.
  [[nodiscard]] constexpr int attempts() const noexcept {
    constexpr int most = 16, most_members = 200; // over all attempts
    if (!has_enough())
      return 1;
    const int fitting = most_members / count_;
    return fitting < most ? fitting : most;
  }

private:
  constexpr bool is_out(int candidate) const noexcept {
    return barred_[candidate] || beside_[candidate];
  }
  // Whether each member can have a color of its own.
  constexpr bool has_enough() const noexcept {
    int left = 0;
    for (int i = 0; i < candidates; ++i)
      left += !is_out(i);
    return left >= count_ && !is_over_;
  }
  // The allowed candidates in turn, from the second member on.
  constexpr void share(category_choice& out, int first) const noexcept {
    int allowed[candidates]{first}, count = 0;
    for (int i = 0; i < candidates; ++i)
      if (!is_out(i))
        allowed[count++] = i;
    out.member[0] = first;
    for (int k = 1; k < count_; ++k)
      out.member[k] = allowed[count == 0 ? 0 : k % count];
  }

  constexpr void add(const category_look& look) noexcept {
    lay_out(looks_, look.options);
    for (const hex other : look.avoid)
      keep_clear(looks_, other, look.options,
                 look.wide
                     ? sights::kinds
                     : clear_kinds(look.options, count_, static_cast<int>(look.avoid.size())));
    ++looks_;
  }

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
      if (const double off = there[1] > 0 ? hue_distance(there[2], value_[look][i][2]) : 360;
          off < options.clear_of)
        (off < options.clear_of / 2 ? barred_ : beside_)[i] = true;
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
  constexpr void weigh() noexcept {
    constexpr double part_of_even = 0.65, most_kept = 45;
    const double even = part_of_even * 360 / count_;
    const double kept = even < most_kept ? even : most_kept;
    for (int i = 0; i < hues_; ++i) {
      const double turn = hue_distance(i * 360.0 / hues_, 0);
      weight_[i] = turn < kept ? turn * turn / (kept * kept) : 1.0;
    }
    // One hue at two lightnesses, when no other is left: better than one color twice.
    constexpr double last_resort = 0.02;
    weight_[0] = last_resort;
  }

  // The candidate of the first member in an attempt, or -1.
  constexpr int first_for(int which) const noexcept {
    // At the middle lightness, and when what a wide set avoids takes all of that, at the others.
    const int rows = is_wide_ ? candidates / hues_ : 1;
    for (int row = 0; row < rows; ++row)
      for (int i = 0; i < hues_; ++i) {
        const int turned = i % 2 == 0 ? (hues_ - i / 2) % hues_ : (i + 1) / 2;
        if (!is_out(row * hues_ + turned) && which-- == 0)
          return row * hues_ + turned;
      }
    return -1;
  }

  // Squared, in Oklab, to the first `kinds` of the visions.
  constexpr double distance(int i, int j, int kinds) const noexcept {
    double least = 4;
    for (int look = 0; look < looks_; ++look)
      for (int at = 3 * sights::kinds * look, end = at + 3 * kinds; at < end; at += 3) {
        const double x = seen_[i][at] - seen_[j][at], y = seen_[i][at + 1] - seen_[j][at + 1],
                     z = seen_[i][at + 2] - seen_[j][at + 2];
        if (const double sum = x * x + y * y + z * z; sum < least)
          least = sum;
      }
    return least;
  }
  // The same, weighted; 0 to a barred one.
  constexpr float apart(int i, int j) const noexcept {
    const int between = i % hues_ - j % hues_;
    const double weight = weight_[between < 0 ? -between : between];
    if (is_out(i) || is_out(j) || i == j)
      return 0;
    return static_cast<float>(distance(i, j, sights::kinds) * weight);
  }

  // Whether the check of a theme would pass the choice. One with a barred member is worse than
  // any without.
  constexpr void judge(category_choice& out) const noexcept {
    double least = 4;
    for (int i = 0; i < count_; ++i) {
      if (is_out(out.member[i]))
        return;
      for (int k = 0; k < i; ++k)
        if (const double now = distance(out.member[i], out.member[k], kinds_); now < least)
          least = now;
    }
    out.least = fmath::sqrt(least);
    out.good = out.least >= needed_;
    // A wide set has room, and is to be as far apart as the usual one that it replaces.
    constexpr double as_usual = 0.045;
    out.ends = out.good && (!is_wide_ || out.least >= as_usual);
  }

  int count_;
  bool is_over_;         // more members were asked for than there are candidates
  bool is_wide_ = false; // category_look::wide
  int looks_ = 0;
  int hues_;                                                  // on the wheel of one lightness
  int kinds_ = sights::kinds;                                 // of the visions that must agree
  double needed_ = 0;                                         // between each two
  tone value_[most_looks][candidates]{};                      // the color of each in each look
  bool barred_[candidates]{};                                 // near a color to avoid, or unclean
  bool beside_[candidates]{};                                 // less near: only in its hue
  bool roomy_ = false;                                        // beside_ was cleared
  double weight_[candidates]{};                               // by the places between two hues
  double seen_[candidates][3 * sights::kinds * most_looks]{}; // Oklab, for each look and vision
};

// Whether a whole set of these options has the contrasts. `last` is the hue that failed last:
// the next lightness most likely fails there too.
constexpr bool is_readable_on(const category_options& options, const needed_contrasts<hex>& grounds,
                              int& last) noexcept {
  // The members nearest to the grounds decide.
  const double edge = grounds.roomier_end() == 0 ? options.stagger : -options.stagger;
  constexpr int hues = 24;
  constexpr double margin = 1.015; // for the rounding to 8 bits
  for (int i = 0; i < hues; ++i) {
    const int now = (last + i) % hues;
    tone shown{options.lightness + edge, 0, now * 360.0 / hues};
    shown[1] = color::max_chroma<color::srgb>(shown[0], shown[2], options.chroma);
    if (!grounds.met_by(color::luminance(shown), margin)) {
      last = now;
      return false;
    }
  }
  return true;
}

// The options with their lightness moved, no further than it takes, to where the whole set has
// the contrasts. All move together: moved one by one, two could become one.
constexpr category_options readable_on(category_options options,
                                       const needed_contrasts<hex>& grounds) noexcept {
  const double end = grounds.roomier_end();
  int last = 0;
  const auto enough = [&](double lightness) {
    category_options moved = options;
    moved.lightness = lightness;
    return is_readable_on(moved, grounds, last);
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
