// How derive.hpp's `derive` carries out the rules of rule.hpp, one role after another.
#pragma once

#include <cstddef>
#include <span>

#include <vtr/theme/core_rules.hpp>
#include <vtr/theme/detail/demands.hpp>
#include <vtr/theme/detail/partners.hpp>
#include <vtr/theme/detail/set_placement.hpp>
#include <vtr/theme/detail/surfaces.hpp>
#include <vtr/theme/harmony.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme::detail {

// A theme of which nothing is derived yet.
template <class Color>
constexpr basic_palette<Color> nothing_yet(const recipe& from, mode which) noexcept {
  basic_palette<Color> out;
  out.shown = which;
  out.wanted = from.wanted;
  return out;
}

// Whether a rule keeps its color apart from others for every vision.
constexpr bool is_kept_apart(const rule& how) noexcept {
  for (int i = 0; i < how.needs.count; ++i)
    if (how.needs.items[i].what == need::kind::apart)
      return true;
  return false;
}

// Derives one theme into a palette, a part at a time: a compiler counts the steps of each
// constant expression, and checked.hpp gives every part an expression of its own. The recipe
// and the palette must outlive the object.
template <class Color>
class derivation {
public:
  using palette = basic_palette<Color>;
  // A theme for more than sRGB starts from the narrower one, and differs from it where a person
  // sees it: a color that comes out as good as the same is that one, when it has all that is asked
  // of it here too. But a role with the color of another has it exactly. A set of categories has
  // its colors from there always: chosen again, a lane that is blue on one screen would be green on
  // another.
  static constexpr bool is_wide = is_wide_color<Color>;
  static constexpr int rules = static_cast<int>(sizeof core_rules / sizeof core_rules[0]);
  // The two colors that a recipe gives, and the role of each rule: `other_partner` comes next.
  static constexpr int core_roles = 2 + rules;
  static constexpr int core_parts = [] {
    if constexpr (!is_wide)
      return 12;
    // The surfaces, then each rule alone, and a second look at each that is kept apart.
    int out = 1 + rules - surface_count;
    for (int i = surface_count; i < rules; ++i)
      out += is_kept_apart(core_rules[i].how) ? 1 : 0;
    return out;
  }();

  // The library's own parts: those of a third color come after the others, when there is one.
  static constexpr int library_parts(const recipe& from) noexcept {
    return core_parts + (from.has_third() ? third_parts : 0);
  }
  static constexpr int parts(const recipe& from) noexcept {
    return library_parts(from) + from.additions.count;
  }
  // The addition that a part derives, when it is a set of categories: that part needs both
  // modes, and is place_sets followed by take. Null for the other parts, which are run's.
  static constexpr const addition* set_of(const recipe& from, int part) noexcept {
    if (is_wide || part < library_parts(from))
      return nullptr;
    const addition& each = from.additions.items[part - library_parts(from)];
    return each.how.how == rule::kind::categories ? &each : nullptr;
  }

  constexpr derivation(const recipe& from, palette& out) noexcept
    requires(!is_wide)
      : recipe_(from), out_(out) {}
  // `narrower` is the theme for the next narrower gamut, whole, which must outlive the object.
  constexpr derivation(const recipe& from, palette& out, const palette& narrower) noexcept
    requires is_wide
      : recipe_(from), out_(out), narrower_(&narrower) {}

  constexpr void run(int part) noexcept {
    if (const int own = part - library_parts(recipe_); own >= 0) {
      add(recipe_.additions.items[own]);
      return;
    }
    if (part >= core_parts) {
      run_third(part - core_parts);
      return;
    }
    if (part == 0) {
      put(roles::brand, taken(recipe_.seed, roles::brand));
      put(roles::partner,
          recipe_.has_second ? taken(recipe_.second_seed, roles::partner) : partner());
    }
    const int first = first_rule(part), end = first_rule(part + 1);
    for (int i = first; i < end; ++i)
      put_by(core_rules[i].how, core_rules[i].who, role::single);
    if (part == 0)
      follow_surfaces();
    if constexpr (is_wide)
      if (first == end)
        tell_apart_everywhere(core_rules[first - 1]);
  }

  // Puts the color that the third starts from in the theme. Part 0 is all that it needs.
  constexpr void put_other_partner() noexcept {
    put(roles::other_partner, recipe_.third_from == third_color::given
                                  ? taken(recipe_.third_seed, roles::other_partner)
                                  : found_other_partner());
  }

  // Puts the colors of a set in the theme.
  template <class Placed>
  constexpr void take(const addition& set, const basic_both_sets<Placed>& placed) noexcept {
    for (int i = 0; i < set.who.count && !out_.dropped; ++i)
      put(set.set ? set.who[i] : role{set.who.name},
          Color(placed.value[static_cast<int>(out_.shown)][i]));
  }

private:
  static constexpr int rules_of_third =
      static_cast<int>(sizeof third_rules / sizeof third_rules[0]);
  // Each rule alone, and after the first the step aside.
  static constexpr int third_parts = rules_of_third + 1;

  constexpr void run_third(int part) noexcept {
    if (part == 0)
      put_other_partner();
    if (part == 1) {
      if (recipe_.third_from == third_color::found &&
          recipe_.replacement_of(roles::third, out_.shown) == nullptr)
        step_aside(out_.value[out_.index(roles::third)]);
      return;
    }
    const core_rule& each = third_rules[part == 0 ? 0 : part - 1];
    put_by(each.how, each.who, role::single);
  }

  // Moves the third color to the nearest shade that nobody takes for `accent`, `second` or
  // `danger`: one that is no near color of theirs either, or when that is far off, one that every
  // vision can tell from them. When that is farther still it stays: a green that has to go nearly
  // black for it is no third color, and the remark says who takes it for what.
  constexpr void step_aside(Color& now) const noexcept {
    constexpr double step = 0.01;
    constexpr int near_enough = 12, too_far = 25; // steps of lightness
    const Color others[] = {read(roles::accent, role::single), read(roles::second, role::single),
                            read(roles::danger, role::single)};
    Color later[decltype(rule::needs)::most]{};
    demands<Color, is_wide ? 2 : 1> asked(now, out_.wanted, out_.shown);
    ask(asked, third_rules[0].how, third_rules[0].how.needs.count, role::single, later);
    for (const Color& each : others)
      asked.add({need::kind::apart, {}, {third_apart, third_apart}}, {&each, 1});
    const auto is_far = [&](const Color& value) {
      for (const Color& each : others)
        if (close(value, each))
          return false;
      return true;
    };
    const tone from = tone_of(now);
    for (const bool far : {true, false}) {
      const auto good = [&](const Color& value) {
        return (!far || is_far(value)) && asked.holds(value);
      };
      if (good(now))
        return;
      // As light as in the narrower theme, where that will do: not brighter here and darker there.
      if constexpr (is_wide)
        if (const Color same =
                Color::fitted(shaded(from, tone_of(narrower_->value[out_.index(roles::third)])[0]));
            good(same)) {
          now = same;
          return;
        }
      for (int i = 1; i <= (far ? near_enough : too_far); ++i)
        for (const double way : {step, -step})
          if (const double lightness = from[0] + way * i; lightness > 0 && lightness < 1)
            if (const Color value = Color::fitted(shaded(from, lightness)); good(value)) {
              now = value;
              return;
            }
    }
  }

  // The rule that a part begins with. A part without a rule is the second look at the last one.
  static constexpr int first_rule(int part) noexcept {
    static_assert(is_wide || rules / core_parts >= surface_count, "part 0 has the surfaces");
    if (!is_wide || part == 0)
      return rules * part / core_parts;
    int out = surface_count;
    for (int at = 1; at < part; ++out)
      at += is_kept_apart(core_rules[out].how) ? 2 : 1;
    return out;
  }

  // Moves a color of the library's own that a screen with less than its gamut would show too
  // near to one that its rule keeps it apart from, when a shade is apart on both kinds. The cut
  // to sRGB stands for the one to P3: no seed was found whose colors only that one brings near.
  constexpr void tell_apart_everywhere(const core_rule& each) noexcept
    requires is_wide
  {
    if (recipe_.replacement_of(each.who, out_.shown) != nullptr)
      return;
    Color& now = out_.value[out_.index(each.who)];
    Color later[decltype(rule::needs)::most]{};
    demands<Color, 2> asked(now, out_.wanted, out_.shown);
    ask(asked, each.how, each.how.needs.count, role::single, later);
    // Less than the rule aims at is enough here, and leaves room for the rounding to bytes.
    constexpr double enough = 0.052;
    asked.allow(told_apart_with_room - enough);
    if (asked.holds(now))
      return;
    asked.allow(enough - told_apart_with_room);
    if (const Color found = asked.moved_apart(); asked.holds(found))
      now = found;
  }

  // The color that was given for a role: that of the narrower theme, when that one has it.
  constexpr Color taken(const given_color& given, const role& who) const noexcept {
    if constexpr (is_wide)
      if (given.widest < gamut_of<typename Color::space>)
        if (const int at = narrower_->index(who); at >= 0)
          return narrower_->value[at];
    return given.template in<Color>();
  }

  // The color that a rule gives a role, put in the theme.
  constexpr void put_by(const rule& how, const role& who, int member) noexcept {
    if constexpr (is_wide)
      if (out_.count < palette::most) {
        const Color& before = narrower_->value[out_.count];
        const Color now = how.how == rule::kind::categories ? before : color(how, member);
        put(who, is_as_good(how, member, now, before) ? before : now);
        return;
      }
    put(who, color(how, member));
  }
  // Whether nobody sees a difference between the two, and `before` has what the rule asks here.
  constexpr bool is_as_good(const rule& how, int member, const Color& now,
                            const Color& before) const noexcept
    requires is_wide
  {
    constexpr double visible = 0.02;
    if (difference(now, before) >= visible)
      return false;
    // The color of another role is that color to the digit: a button in the brand color that
    // was picked.
    if (how.how == rule::kind::like && now == read(how.from, member))
      return now == before;
    if (how.how == rule::kind::ink || how.how == rule::kind::step) {
      const int fill = out_.index_for(how.from, member);
      // One step from the fill, as it was there.
      if (fill < 0 || (how.how == rule::kind::step && out_.value[fill] != narrower_->value[fill]))
        return false;
      const Color other = how.how == rule::kind::ink ? out_.value[fill] : read(how.to, member);
      if (!has_contrast(before, other, for_text.at(out_.wanted)))
        return false;
    }
    if (how.needs.count == 0)
      return true;
    Color later[decltype(rule::needs)::most]{};
    demands<Color> asked(before, out_.wanted, out_.shown);
    ask(asked, how, how.needs.count, member, later);
    // The rules of the library aim at more than is checked, a program's at just that.
    if (out_.count < core_roles)
      asked.allow(told_apart_with_room - told_apart);
    return asked.holds(before);
  }

  // The surfaces that the program did not give go where those it gave put them.
  constexpr void follow_surfaces() noexcept {
    surface_colors<Color> all;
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
      put_by(each.how, role{each.who.name}, role::single);
    else
      for (int i = 0; i < each.who.count && !out_.dropped; ++i)
        put_by(each.how, each.who[i], i);
  }

  // The color of a role that a rule names; for member `member` of a set, its own member of
  // the named set. A name that no color has yet is black, and the check reports it.
  constexpr Color read(const role& name, int member) const noexcept {
    const int at = out_.index_for(name, member);
    return at < 0 ? Color{} : out_.value[at];
  }

  constexpr void put(const role& who, const Color& value) noexcept {
    if (out_.count == palette::most) {
      out_.dropped = true;
      return;
    }
    const replacement* best = recipe_.replacement_of(who, out_.shown);
    out_.who[out_.count] = who;
    out_.value[out_.count++] = best != nullptr ? taken(best->color, who) : value;
  }

  constexpr Color color(const rule& how, int member) const noexcept {
    return grounded(how, base(how, member), member);
  }

  // The color before readable_on, seen_on and apart_from.
  constexpr Color base(const rule& how, int member) const noexcept {
    const double amount = how.amount[out_.shown];
    switch (how.how) {
    case rule::kind::like:
      return read(how.from, member);
    case rule::kind::mix:
      return mix_of(read(how.from, member), read(how.to, member), amount);
    case rule::kind::ink:
      return ink_for(read(how.from, member), for_text.at(out_.wanted));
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
    return Color::fitted(out);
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
  constexpr Color stepped(const Color& fill, const Color& on, double amount) const noexcept {
    constexpr double black = 0.13, pale = 0.93;
    const double whole = active[out_.shown];
    const tone from = tone_of(fill);
    const double needed = for_text.at(out_.wanted);
    const auto moved = [&](double way) {
      return Color::fitted(shaded(from, (way > 0 && from[0] < black ? black : from[0]) + way));
    };
    const auto fits = [&](double way, double most) {
      const double lightness = (way > 0 && from[0] < black ? black : from[0]) + way;
      return lightness >= black && lightness <= most && has_contrast(moved(way), on, needed);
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
  constexpr Color partner() const noexcept {
    tone from = tone_of(recipe_.seed.template in<Color>());
    double hue = clear_of_danger(from[2] + degrees_of(recipe_.turn), from[2] + 180);
    if (from[1] < nearly_grey) {
      hue = from[1] < no_hue ? lent_hue : clear_of_danger(from[2], from[2]);
      from[1] = lent_chroma;
    }
    // A wider theme has it as light as the narrower, whose second color it is, and stronger.
    if constexpr (is_wide)
      return Color::fitted({tone_of(narrower_->value[1])[0], from[1], hue});
    return Color::fitted({lightness_of_partner(from[0], hue), from[1], hue});
  }
  // The other partner, made in the same way. A wider theme has the hue of the narrower too: found
  // again, it could go to the other side of a color that it keeps clear of.
  constexpr Color found_other_partner() const noexcept {
    const tone from = tone_of(recipe_.seed.template in<Color>());
    const double chroma = from[1] < nearly_grey ? lent_quietly : from[1];
    if constexpr (is_wide) {
      const tone before = tone_of(narrower_->value[core_roles]);
      return Color::fitted({before[0], chroma, before[2]});
    }
    const double hue = other_hue(recipe_, from, tone_of(out_.value[1]));
    return Color::fitted({lightness_of_partner(from[0], hue), chroma, hue});
  }

  // A hue that is too near the red of `danger`, moved to the edge of what is not: the edge
  // nearer to `opposite`, which contrasts more with the brand.
  static constexpr double clear_of_danger(double hue, double opposite) noexcept {
    if (hue_distance(hue, danger_hue) >= kept_from_danger)
      return hue;
    const double up = danger_hue + kept_from_danger, down = danger_hue - kept_from_danger;
    return hue_distance(up, opposite) <= hue_distance(down, opposite) ? up : down;
  }

  // The color moved to where it has all that its rule asks. When no shade has, a contrast that
  // was asked last gives way, then the one before it: a color given for a tint may cost the
  // text its contrast there, but not on the page as well.
  constexpr Color grounded(const rule& how, const Color& start, int member) const noexcept {
    if (has_contrasts(how, start, member))
      return start;
    Color nearest = start;
    Color later[decltype(rule::needs)::most]{};
    for (int kept = how.needs.count; kept > 0; --kept) {
      demands<Color> asked(start, out_.wanted, out_.shown);
      ask(asked, how, kept, member, later);
      const Color found = asked.met();
      if (asked.holds(found))
        return found;
      if (kept == how.needs.count)
        nearest = found;
      if (!how.needs.items[kept - 1].is_contrast())
        break;
    }
    return nearest;
  }
  // The first `kept` needs of a rule, with the colors they name. `later` has room for each, and
  // must outlive `asked`.
  template <int Screens>
  constexpr void ask(demands<Color, Screens>& asked, const rule& how, int kept, int member,
                     Color* later) const noexcept {
    for (int i = 0; i < kept; ++i) {
      const need& each = how.needs.items[i];
      if (const auto named = named_by(each.other, member, later[i]); !named.empty())
        asked.add(each, named); // a name that no color has is the check's to report
    }
  }
  // Whether contrasts are all that a rule asks, if anything, and a color has them: of most
  // colors they are, and laying out the search is then the greater part of the work.
  constexpr bool has_contrasts(const rule& how, const Color& start, int member) const noexcept {
    for (const need& each : how.needs)
      if (!each.is_contrast())
        return false;
    const auto light = light_of(start);
    Color later{};
    for (const need& each : how.needs)
      for (const Color& other : named_by(each.other, member, later))
        if (!has_contrast(start, other, each.contrast_at(out_.wanted),
                          contrast_of(light, light_of(other))))
          return false;
    return true;
  }
  // The colors that a need names. A role that is derived later has one already when the program
  // gave it: that one is put in `later`.
  constexpr std::span<const Color> named_by(const role& name, int member,
                                            Color& later) const noexcept {
    if (const auto known = out_.of(out_.meant(name, member, size_)); !known.empty())
      return known;
    const replacement* const given = recipe_.replacement_of(name, out_.shown);
    if (given == nullptr)
      return {};
    later = taken(given->color, name);
    return {&later, 1};
  }

  const recipe& recipe_;
  palette& out_;
  const palette* narrower_ = nullptr;
  int size_ = 0; // of the set whose members are being derived; 0 for a single role
};

} // namespace vtr::theme::detail
