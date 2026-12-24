// How derive.hpp's `derive` carries out the rules of rule.hpp, one role after another.
#pragma once

#include <cstddef>
#include <span>

#include <vtr/theme/categories.hpp>
#include <vtr/theme/core_rules.hpp>
#include <vtr/theme/harmony.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme::detail {

// How far a fill must be from what it lies on, in Oklab. One that is nearly grey needs more
// than `asked`, or it looks switched off.
constexpr double needed_difference(double asked, hex fill) noexcept {
  constexpr double grey = 0.05, for_grey = 0.5; // of chroma; of difference, at none
  const double chroma = tone_of(fill)[1];
  return asked > 0 && chroma < grey ? for_grey + (asked - for_grey) * chroma / grey : asked;
}

// The colors of a set of categories in both modes. Its hues are chosen once, for both: a room
// that is purple by day is purple at night.
struct both_sets {
  hex value[2][palette::most]{}; // by mode, then by member
};

// A theme of which nothing is derived yet.
constexpr palette nothing_yet(const recipe& from, mode which) noexcept {
  palette out;
  out.shown = which;
  out.wanted = from.wanted;
  return out;
}

// Derives one theme into a palette, a part at a time: a compiler counts the steps of each
// constant expression, and checked.hpp gives every part an expression of its own. The recipe
// and the palette must outlive the object.
class derivation {
public:
  static constexpr int core_parts = 3;

  static constexpr int parts(const recipe& from) noexcept {
    return core_parts + from.additions.count;
  }
  // The addition that a part derives, when it is a set of categories: that part needs both
  // modes, and is place_sets followed by take. Null for the other parts, which are run's.
  static constexpr const addition* set_of(const recipe& from, int part) noexcept {
    if (part < core_parts)
      return nullptr;
    const addition& each = from.additions.items[part - core_parts];
    return each.how.how == rule::kind::categories ? &each : nullptr;
  }

  constexpr derivation(const recipe& from, palette& out) noexcept : recipe_(from), out_(out) {}

  constexpr void run(int part) noexcept {
    if (part >= core_parts) {
      add(recipe_.additions.items[part - core_parts]);
      return;
    }
    if (part == 0) {
      put(roles::brand, recipe_.seed.value);
      put(roles::partner, recipe_.has_second ? recipe_.second_seed.value : partner());
    }
    constexpr int rules = static_cast<int>(sizeof core_rules / sizeof core_rules[0]);
    for (int i = rules * part / core_parts; i < rules * (part + 1) / core_parts; ++i)
      put(core_rules[i].who, color(core_rules[i].how, role::single));
  }

  // The colors of a set, given both themes as they are before it.
  static constexpr both_sets place_sets(const addition& set, const palette& light,
                                        const palette& dark) noexcept {
    constexpr by_mode<double> usual_lightness{0.62, 0.74};
    constexpr double blue = 250; // for a brand without a hue
    const palette* const themes[2] = {&light, &dark};
    const tone brand = tone_of(light.value[0]);
    category_look looks[2]{};
    hex avoid[2][few_roles::most]{};
    for (int i = 0; i < 2; ++i) {
      const palette& theme = *themes[i];
      looks[i].options =
          set.how.options.settled(usual_lightness[theme.shown], brand[1] == 0 ? blue : brand[2]);
      needed_contrasts needed;
      bool any = false;
      for (const need& each : set.how.needs)
        if (each.what == need::kind::readable) {
          needed.add(read_from(theme, each.other, role::single), each.contrast_at(theme.wanted));
          any = true;
        }
      if (any)
        looks[i].options = readable_on(looks[i].options, needed);
      std::size_t avoided = 0;
      for (const role& each : set.how.avoid)
        avoid[i][avoided++] = read_from(theme, each, role::single);
      looks[i].avoid = {avoid[i], avoided};
    }
    constexpr int most = category_search::candidates;
    const category_search found(set.who.count < most ? set.who.count : most, looks);
    both_sets out;
    for (int look = 0; look < 2; ++look)
      for (int i = 0; i < set.who.count && i < palette::most; ++i)
        out.value[look][i] = i < most ? found.color_of(look, i) : out.value[look][i % most];
    return out;
  }
  // Puts the colors of a set in the theme.
  constexpr void take(const addition& set, const both_sets& placed) noexcept {
    for (int i = 0; i < set.who.count && !out_.dropped; ++i)
      put(set.set ? set.who[i] : role{set.who.name}, placed.value[static_cast<int>(out_.shown)][i]);
  }

private:
  constexpr void add(const addition& each) noexcept {
    if (!each.set)
      put(role{each.who.name}, color(each.how, role::single));
    else
      for (int i = 0; i < each.who.count && !out_.dropped; ++i)
        put(each.who[i], color(each.how, i));
  }

  // The color of a role that a rule names; for member `member` of a set, its own member of
  // the named set. A name that no color has yet is black, and the check reports it.
  static constexpr hex read_from(const palette& theme, const role& name, int member) noexcept {
    const int at = theme.index_for(name, member);
    return at < 0 ? hex{} : theme.value[at];
  }
  constexpr hex read(const role& name, int member) const noexcept {
    return read_from(out_, name, member);
  }

  constexpr void put(const role& who, hex value) noexcept {
    if (out_.count == palette::most) {
      out_.dropped = true;
      return;
    }
    const replacement* best = recipe_.replacement_of(who, out_.shown);
    out_.who[out_.count] = who;
    out_.value[out_.count++] = best != nullptr ? best->color.value : value;
  }

  constexpr hex color(const rule& how, int member) const noexcept {
    return grounded(how, base(how, member), member);
  }

  // The color before readable_on, seen_on and apart_from.
  constexpr hex base(const rule& how, int member) const noexcept {
    const double amount = how.amount[out_.shown];
    switch (how.how) {
    case rule::kind::like:
      return read(how.from, member);
    case rule::kind::mix:
      return mixed(read(how.from, member), read(how.to, member), amount);
    case rule::kind::ink:
      return ink(read(how.from, member), for_text.at(out_.wanted));
    case rule::kind::step:
      return stepped(read(how.from, member), read(how.to, member), amount);
    case rule::kind::fixed:
    case rule::kind::categories: // place_sets has them
      break;
    }
    tone out = how.value[out_.shown];
    if (!how.from.name.empty())
      tint_like(out, tone_of(read(how.from, member)));
    steer(out, how.avoid, member);
    return fitted(out);
  }

  // Gives a neutral a trace of the brand's hue: less of it for a brand that is nearly grey,
  // and for yellow and green, which look unclean when they are almost grey.
  static constexpr void tint_like(tone& neutral, const tone& brand) noexcept {
    constexpr double full_strength = 0.06; // of the brand's chroma
    constexpr double unclean = 110, reach = 45, least = 0.35;
    double part = brand[1] < full_strength ? brand[1] / full_strength : 1.0;
    if (const double off = hue_distance(brand[2], unclean); off < reach)
      part *= least + (1 - least) * off / reach;
    neutral[1] *= part;
    neutral[2] = brand[2];
  }

  // Turns a hue away from another that is close, so that a red brand and the red of a failure
  // are not one red. The turn is small: the red stays a red.
  constexpr void steer(tone& value, const few_roles& others, int member) const noexcept {
    constexpr double close = 26, most = 12, strong = 0.06, tie = 5;
    double hue[few_roles::most]{};
    int count = 0;
    double nearest = 360;
    for (const role& each : others)
      if (const tone other = tone_of(read(each, member)); other[1] >= strong) {
        hue[count++] = other[2];
        if (const double now = hue_distance(value[2], other[2]); now < nearest)
          nearest = now;
      }
    if (nearest >= close)
      return;
    const double turn = close - nearest < most ? close - nearest : most;
    // The side that ends farther from the nearest of the others; when the two sides are about
    // as good, the one farther from all of them.
    double least[2] = {360, 360}, sum[2] = {0, 0};
    for (int side = 0; side < 2; ++side)
      for (int i = 0; i < count; ++i) {
        const double now = hue_distance(value[2] + (side == 0 ? -turn : turn), hue[i]);
        sum[side] += now;
        if (now < least[side])
          least[side] = now;
      }
    const double lead = least[1] - least[0];
    const bool up = lead > tie || (lead > -tie && sum[1] > sum[0]);
    value[2] += up ? turn : -turn;
  }

  // Darker in a light theme and lighter in a dark one, or the other way when the text on the
  // fill would lose its contrast.
  constexpr hex stepped(hex fill, hex on, double amount) const noexcept {
    const tone from = tone_of(fill);
    const double first = out_.shown == mode::light ? -amount : amount;
    const double needed = for_text.at(out_.wanted);
    for (const double way : {first, -first}) {
      const double lightness = from[0] + way;
      if (lightness < 0 || lightness > 1)
        continue;
      const hex moved = fitted(shaded(from, lightness));
      if (contrast(moved, on) >= needed)
        return moved;
    }
    return fill;
  }

  // The partner found from the brand color: its hue turned, kept clear of the red of
  // `danger`, and its lightness brought near to where the new hue is strongest, since the
  // partner of a yellow is a blue, not a pale one.
  //
  // A grey has nothing across the wheel, and two greys are no theme: its partner is the hue
  // it leans to, or a blue when it leans nowhere, at full strength.
  constexpr hex partner() const noexcept {
    tone from = tone_of(recipe_.seed.value);
    double hue = clear_of_danger(from[2] + degrees_of(recipe_.turn), from[2] + 180);
    constexpr double grey = 0.03, trace = 0.003, full = 0.12, blue = 250;
    if (from[1] < grey) {
      hue = from[1] < trace ? blue : clear_of_danger(from[2], from[2]);
      from[1] = full;
    }
    double strongest = 0.5, chroma = 0;
    for (double lightness = 0.5; lightness < 0.86; lightness += 0.05)
      if (const double now = color::max_chroma<color::srgb>(lightness, hue); now > chroma)
        chroma = now, strongest = lightness;
    constexpr double kept = 0.35; // of the brand's own lightness
    return fitted({strongest + (from[0] - strongest) * kept, from[1], hue});
  }

  // A hue that is too near the red of `danger`, moved to the edge of what is not: the edge
  // nearer to `opposite`, which contrasts more with the brand.
  static constexpr double clear_of_danger(double hue, double opposite) noexcept {
    constexpr double kept = 32;
    if (hue_distance(hue, danger_hue) >= kept)
      return hue;
    const double up = danger_hue + kept, down = danger_hue - kept;
    return hue_distance(up, opposite) <= hue_distance(down, opposite) ? up : down;
  }

  constexpr hex grounded(const rule& how, hex start, int member) const noexcept {
    if (how.needs.count == 0)
      return start;
    constexpr int most = decltype(how.needs)::most;
    needed_contrasts contrasts, ends; // what is readable; everything, for the likely end
    color::color<color::oklab, double> behind[most]{};
    sights unlike[most]{};
    double difference[most]{}, distance[most]{};
    int fills = 0, others = 0;
    for (const need& each : how.needs) {
      const hex other = read(each.other, member);
      if (each.what == need::kind::apart) {
        unlike[others] = sights(other);
        distance[others++] = each.least[0];
        continue;
      }
      ends.add(other, 1);
      if (each.what == need::kind::readable) {
        contrasts.add(other, each.contrast_at(out_.wanted));
      } else {
        behind[fills] = other.as<color::oklab>();
        difference[fills++] = needed_difference(each.difference_in(out_.shown), start);
      }
    }
    const double text_needed = for_text.at(out_.wanted);

    return nearest_shade(start, ends.roomier_end(), [&](hex value) {
      if (!contrasts.met_by(luminance(value)))
        return false;
      if (fills > 0) {
        const auto here = value.as<color::oklab>();
        for (int i = 0; i < fills; ++i)
          if (color::delta_e_ok(here, behind[i]) < difference[i])
            return false;
        if (!carries_text(value, text_needed))
          return false;
      }
      if (others == 0)
        return true;
      const sights here(value);
      for (int i = 0; i < others; ++i)
        if (least_distance(here, unlike[i]) < distance[i])
          return false;
      return true;
    });
  }

  const recipe& recipe_;
  palette& out_;
};

} // namespace vtr::theme::detail
