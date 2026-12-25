// How derive.hpp's `derive` carries out the rules of rule.hpp, one role after another.
#pragma once

#include <cstddef>
#include <span>

#include <vtr/theme/categories.hpp>
#include <vtr/theme/core_rules.hpp>
#include <vtr/theme/detail/demands.hpp>
#include <vtr/theme/detail/surfaces.hpp>
#include <vtr/theme/harmony.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme::detail {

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
  static constexpr int core_parts = 12;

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
    if (part == 0) {
      static_assert(rules / core_parts >= surface_count, "the surfaces are derived in part 0");
      follow_surfaces();
    }
  }

  // What the rule of a set asks in one theme, given that theme as it is before the set.
  struct set_look {
    category_options options{};
    hex avoid[palette::most]{};
    std::size_t avoided = 0;
    bool wide = false;
    bool readable = true; // some lightness has the contrasts for every member

    [[nodiscard]] constexpr category_look view() const noexcept {
      return {options, {avoid, avoided}, wide};
    }
  };
  static constexpr set_look look_of(const addition& set, const palette& theme,
                                    bool wide = false) noexcept {
    constexpr by_mode<double> usual_lightness{0.62, 0.74};
    constexpr double blue = 250; // for a brand without a hue
    const tone brand = tone_of(theme.value[0]);
    set_look out;
    for (const role& each : set.how.avoid)
      for (const hex one : theme.of(theme.meant(each, role::single, 0)))
        if (out.avoided < palette::most)
          out.avoid[out.avoided++] = one;
    out.wide = wide;
    out.options = set.how.options.settled(usual_lightness[theme.shown],
                                          brand[1] == 0 ? blue : brand[2], wide);
    needed_contrasts needed;
    for (const need& each : set.how.needs)
      if (each.is_contrast())
        needed.add(theme.of(theme.meant(each.other, role::single, 0)),
                   each.contrast_at(theme.wanted));
    if (!needed.empty())
      out.options = readable_on(out.options, needed);
    int first = 0;
    out.readable = !wide || needed.empty() || is_readable_on(out.options, needed, first);
    return out;
  }
  // The colors of a choice from it.
  static constexpr both_sets sets_of(const addition& set, const category_wheel& wheel,
                                     const category_choice& chosen) noexcept {
    constexpr int most = category_wheel::candidates;
    both_sets out;
    for (int look = 0; look < 2; ++look)
      for (int i = 0; i < set.who.count && i < palette::most; ++i)
        out.value[look][i] =
            i < most ? wheel.color_of(look, chosen.member[i]) : out.value[look][i % most];
    return out;
  }
  static constexpr both_sets place_sets(const addition& set, const palette& light,
                                        const palette& dark) noexcept {
    const set_look in_light = look_of(set, light), in_dark = look_of(set, dark);
    if (spreads(set.how.options, in_light.avoided)) {
      const set_look wide_light = look_of(set, light, true), wide_dark = look_of(set, dark, true);
      const category_wheel wide =
          category_wheel(set.who.count, wide_light.view()).with(wide_dark.view());
      if (const category_choice best = wide.best_of_all();
          best.good && wide_light.readable && wide_dark.readable)
        return sets_of(set, wide, best);
    }
    const category_wheel wheel =
        category_wheel(set.who.count, in_light.view()).with(in_dark.view());
    return sets_of(set, wheel, wheel.choose());
  }
  // Puts the colors of a set in the theme.
  constexpr void take(const addition& set, const both_sets& placed) noexcept {
    for (int i = 0; i < set.who.count && !out_.dropped; ++i)
      put(set.set ? set.who[i] : role{set.who.name}, placed.value[static_cast<int>(out_.shown)][i]);
  }

private:
  // The surfaces that the program did not give go where those it gave put them.
  constexpr void follow_surfaces() noexcept {
    surface_colors all;
    double lightness[surface_count]{};
    for (int i = 0; i < surface_count; ++i) {
      all.value[i] = out_.value[out_.index(surface_roles[i])];
      all.given[i] = recipe_.replacement_of(surface_roles[i], out_.shown) != nullptr;
      lightness[i] = core_rules[i].how.value[out_.shown][0];
    }
    if (all.count_given() == 0)
      return;
    all = placed(all, lightness, out_.shown, out_.wanted);
    for (int i = 0; i < surface_count; ++i)
      out_.value[out_.index(surface_roles[i])] = all.value[i];
  }

  constexpr void add(const addition& each) noexcept {
    size_ = each.set ? each.who.count : 0;
    if (!each.set)
      put(role{each.who.name}, color(each.how, role::single));
    else
      for (int i = 0; i < each.who.count && !out_.dropped; ++i)
        put(each.who[i], color(each.how, i));
  }

  // The color of a role that a rule names; for member `member` of a set, its own member of
  // the named set. A name that no color has yet is black, and the check reports it.
  constexpr hex read(const role& name, int member) const noexcept {
    const int at = out_.index_for(name, member);
    return at < 0 ? hex{} : out_.value[at];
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
  // fill would lose its contrast. Below `black` a screen shows no difference, so a step goes
  // no lower, and one up starts there; above `pale` a color is gone, and little shows either.
  //
  // The way is one that has room for a whole step, that of a pressed button, where there is
  // one: under the pointer and pressed, a button goes the same way.
  constexpr hex stepped(hex fill, hex on, double amount) const noexcept {
    constexpr double black = 0.13, pale = 0.93;
    const double whole = active[out_.shown];
    const tone from = tone_of(fill);
    const double needed = for_text.at(out_.wanted);
    const auto moved = [&](double way) {
      return fitted(shaded(from, (way > 0 && from[0] < black ? black : from[0]) + way));
    };
    const auto fits = [&](double way, double most) {
      const double lightness = (way > 0 && from[0] < black ? black : from[0]) + way;
      return lightness >= black && lightness <= most && contrast(moved(way), on) >= needed;
    };
    const double up = out_.shown == mode::light ? -1 : 1;
    for (const double way : {up, -up})
      if (fits(way * (amount > whole ? amount : whole), pale) && fits(way * amount, pale))
        return moved(way * amount);
    for (const double way : {up, -up})
      if (fits(way * amount, 1))
        return moved(way * amount);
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

  // The color moved to where it has all that its rule asks. When no shade has, a contrast that
  // was asked last gives way, then the one before it: a color given for a tint may cost the
  // text its contrast there, but not on the page as well.
  constexpr hex grounded(const rule& how, hex start, int member) const noexcept {
    if (has_contrasts(how, start, member))
      return start;
    hex nearest = start;
    for (int kept = how.needs.count; kept > 0; --kept) {
      demands asked(start, out_.wanted, out_.shown);
      for (int i = 0; i < kept; ++i) {
        const need& each = how.needs.items[i];
        if (const auto named = named_by(each.other, member); !named.empty())
          asked.add(each, named); // a name that no color has is the check's to report
      }
      const hex found = asked.met();
      if (asked.holds(found))
        return found;
      if (kept == how.needs.count)
        nearest = found;
      if (!how.needs.items[kept - 1].is_contrast())
        break;
    }
    return nearest;
  }
  // Whether contrasts are all that a rule asks, if anything, and a color has them: of most
  // colors they are, and laying out the search is then the greater part of the work.
  constexpr bool has_contrasts(const rule& how, hex start, int member) const noexcept {
    for (const need& each : how.needs)
      if (!each.is_contrast())
        return false;
    const double light = luminance(start);
    for (const need& each : how.needs)
      for (const hex other : named_by(each.other, member))
        if (color::contrast_of_luminance(light, luminance(other)) < each.contrast_at(out_.wanted))
          return false;
    return true;
  }
  // The colors that a need names. A role that is derived later has one already when the program
  // gave it.
  constexpr std::span<const hex> named_by(const role& name, int member) const noexcept {
    if (const auto known = out_.of(out_.meant(name, member, size_)); !known.empty())
      return known;
    const replacement* const later = recipe_.replacement_of(name, out_.shown);
    return later != nullptr ? std::span<const hex>(&later->color.value, 1) : std::span<const hex>();
  }

  const recipe& recipe_;
  palette& out_;
  int size_ = 0; // of the set whose members are being derived; 0 for a single role
};

} // namespace vtr::theme::detail
