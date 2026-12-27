// How check.hpp's `check` goes through a recipe and the colors derived from it.
#pragma once

#include <span>
#include <string_view>

#include <vtr/theme/core_rules.hpp>
#include <vtr/theme/detail/category_search.hpp>
#include <vtr/theme/detail/surfaces.hpp>
#include <vtr/theme/finding.hpp>
#include <vtr/theme/harmony.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme::detail {

// Lower-case letters, digits and '-', a letter first: a custom property in CSS and, but for
// the '-', a name in C++, with nothing that could end either.
constexpr bool good_name(std::string_view name) noexcept {
  if (name.empty() || name.front() < 'a' || name.front() > 'z')
    return false;
  for (const char c : name)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
      return false;
  return true;
}

// How many colors a set was told to keep clear of.
template <class Color>
constexpr int avoided_by(const rule& how, const basic_palette<Color>& colors) noexcept {
  int out = 0;
  for (const role& each : how.avoid)
    out += colors.meant(each, role::single, 0).count;
  return out;
}

// Checks one theme, a part at a time as derivation does: the recipe and the library's
// requirements, then what the rule of each addition promises, then the recipe's own
// requirements. The recipe and the palette must outlive the object.
//
// With `EveryPair` it is for the library to read (unrounded.hpp) and not for a person: no
// finding is left out for being the effect of another, and none has a suggestion.
template <class Color, bool EveryPair = false>
class examination {
public:
  using palette = basic_palette<Color>;
  using finding = basic_finding<Color>;
  using report = basic_report<Color>;
  static constexpr int core_parts = 2;

  // The library's own parts: one more for a third color.
  static constexpr int library_parts(const recipe& from) noexcept {
    return core_parts + (from.has_third() ? 1 : 0);
  }
  static constexpr int parts(const recipe& from) noexcept {
    return library_parts(from) + from.additions.count + from.requirements.count;
  }

  constexpr examination(const recipe& from, const palette& colors) noexcept
      : recipe_(from), colors_(colors), out_() {}
  // `so_far` is what the parts before found.
  constexpr examination(const recipe& from, const palette& colors, const report& so_far) noexcept
      : recipe_(from), colors_(colors), out_(so_far) {}

  constexpr const report& run(int part) noexcept {
    const int own = part - library_parts(recipe_);
    if (own >= recipe_.additions.count) {
      examine(recipe_.requirements.items[own - recipe_.additions.count]);
      return out_;
    }
    if (own >= 0) {
      examine_rule(recipe_.additions.items[own]);
      return out_;
    }
    if (part == 0)
      examine_recipe();
    constexpr int all = static_cast<int>(sizeof core_requirements / sizeof core_requirements[0]);
    if (part < core_parts)
      for (int i = all * part / core_parts; i < all * (part + 1) / core_parts; ++i)
        examine(core_requirements[i]);
    else
      for (const requirement& each : third_requirements)
        examine(each);
    if (!EveryPair && own == -1 && recipe_.replacements.count > 0)
      keep_causes();
    return out_;
  }

private:
  // For a recipe with overrides, leaves out findings between two colors of the library's own,
  // which nobody could act on:
  // - when another finding names a color that was given, which is the cause;
  // - a fill that is lost: the step from a black button on a dark page is as faint as the
  //   button, of which there is a remark.
  // A text without contrast stays, should it stand alone.
  constexpr void keep_causes() noexcept {
    const auto pair = [](const finding& each) {
      return each.what == kind::contrast || each.what == kind::unseen || each.what == kind::apart;
    };
    const auto named = [&](const finding& each) {
      return recipe_.replacement_of(each.first, colors_.shown) != nullptr ||
             recipe_.replacement_of(each.second, colors_.shown) != nullptr;
    };
    bool cause = false;
    for (const finding& each : out_)
      cause = cause || (pair(each) && named(each));
    int kept = 0;
    for (const finding& each : out_)
      if (!pair(each) || named(each) || (!cause && each.what != kind::unseen))
        out_.items[kept++] = each;
    out_.count = kept;
  }

  using kind = finding_kinds::kind;
  using named_colors = typename palette::run;

  // A span of the palette: one role, or the members of a set.
  struct place {
    int first = 0, count = 0;
  };
  constexpr place locate(const role& name) noexcept {
    const int at = colors_.index_for(name, 0);
    if (at >= 0)
      return {at, static_cast<int>(colors_.all(name).size())};
    missing(name);
    return {};
  }
  // Said once of a name, however often the recipe has it.
  constexpr void missing(const role& name) noexcept {
    for (const finding& each : out_)
      if (each.what == kind::unknown_role && each.first == name)
        return;
    out_.add({.what = kind::unknown_role, .first = name});
  }

  constexpr void examine_recipe() noexcept {
    if (recipe_.seed.widest == gamut::none)
      outside(roles::brand, recipe_.seed);
    if (recipe_.has_second && recipe_.second_seed.widest == gamut::none)
      outside(roles::partner, recipe_.second_seed);
    if (recipe_.third_from == third_color::given && recipe_.third_seed.widest == gamut::none)
      outside(roles::other_partner, recipe_.third_seed);
    if (recipe_.third_from == third_color::found && !recipe_.has_third())
      out_.add({.what = kind::no_third, .first = roles::third});
    if (recipe_.additions.dropped > 0 || recipe_.replacements.dropped > 0 ||
        recipe_.requirements.dropped > 0 || recipe_.exemptions.dropped > 0 || colors_.dropped)
      out_.add({.what = kind::too_long}); // of no role in particular
    for (int i = 0; i < recipe_.replacements.count; ++i)
      examine_replacement(i);
    for (const addition& each : recipe_.additions)
      examine_addition(each);
    for (const exemption& each : recipe_.exemptions) {
      (void)locate(each.first);
      (void)locate(each.second);
    }
    examine_surfaces();
  }

  // A page, a card on it and a menu above that: each lighter than what it lies on, in both
  // modes, or the same. Only of two that the program gave, since the third follows them.
  constexpr void examine_surfaces() noexcept {
    for (int front = 1; front < surface_count; ++front)
      for (int back = 0; back < front; ++back) {
        const int here = colors_.index(surface_roles[front]);
        const int behind = colors_.index(surface_roles[back]);
        if (here < 0 || behind < 0 || !given(here) || !given(behind) || exempt(here, behind))
          continue;
        if (tone_of(colors_.value[here])[0] < tone_of(colors_.value[behind])[0])
          disordered(behind, here);
      }
  }
  constexpr void disordered(int before, int at) noexcept {
    out_.add({.what = kind::order,
              .first = colors_.who[before],
              .second = colors_.who[at],
              .first_color = colors_.value[before],
              .second_color = colors_.value[at]});
  }

  constexpr void examine_replacement(int which) noexcept {
    const replacement& each = recipe_.replacements.items[which];
    if (!each.in[static_cast<int>(colors_.shown)])
      return;
    if (colors_.index(each.who) < 0)
      missing(each.who);
    if (each.color.widest == gamut::none)
      outside(each.who, each.color);
    for (int k = 0; k < which; ++k)
      if (const replacement& other = recipe_.replacements.items[k];
          other.who == each.who && other.in[0] == each.in[0] && other.in[1] == each.in[1])
        out_.add({.what = kind::given_twice, .first = each.who});
  }

  constexpr void examine_addition(const addition& each) noexcept {
    const role first = each.set ? each.who[0] : role{each.who.name};
    if (!good_name(first.name))
      out_.add({.what = kind::bad_name, .first = role{first.name}});
    const int at = colors_.index(first);
    if (at < 0)
      return;      // did not fit: reported as too long
    int named = 0; // colors with the name; more than its own when the name was in use
    for (int i = 0; i < colors_.count; ++i)
      if (colors_.who[i].name == first.name)
        ++named;
    if (named != (each.set ? each.who.count : 1) && !colors_.dropped)
      out_.add({.what = kind::given_twice, .first = role{first.name}});
    // What a rule reads must come before it.
    const auto earlier = [&](const role& name) {
      if (name.name.empty())
        return;
      const int found =
          each.set ? colors_.index_for(name, each.who.count - 1) : colors_.index(name);
      if (found < 0 || found >= at)
        missing(name);
    };
    earlier(each.how.from);
    earlier(each.how.to);
    const auto all_earlier = [&](const role& name) {
      const named_colors meant = meant_by(each, name, each.who.count - 1);
      if (meant.count == 0 || meant.first + meant.count > at)
        missing(name);
    };
    for (const role& name : each.how.avoid)
      all_earlier(name);
    for (const need& asked : each.how.needs)
      all_earlier(asked.other);
    if (each.how.avoid.dropped || each.how.needs.dropped > 0)
      out_.add({.what = kind::too_long, .first = first});
  }

  constexpr void outside(const role& who, const given_color& given) noexcept {
    out_.add({.what = kind::outside,
              .first = who,
              .has_suggestion = true,
              .suggestion = given.template in<Color>()});
  }

  constexpr bool exempt(int first, int second) const noexcept {
    const auto names = [&](const role& name, int at) {
      const role& real = colors_.who[at];
      return name.name == real.name && (name.member == role::single || name.member == real.member);
    };
    for (const exemption& each : recipe_.exemptions)
      if ((names(each.first, first) && names(each.second, second)) ||
          (names(each.first, second) && names(each.second, first)))
        return true;
    return false;
  }

  // The colors meant by a name in what the rule of an addition asks of its member `member`.
  constexpr named_colors meant_by(const addition& each, const role& name,
                                  int member) const noexcept {
    const bool own = each.set && each.how.how != rule::kind::categories;
    return colors_.meant(name, own ? member : role::single, own ? each.who.count : 0);
  }

  // Whether the program chose this color, and not a rule.
  constexpr bool given(int at) const noexcept {
    return recipe_.replacement_of(colors_.who[at], colors_.shown) != nullptr;
  }

  // What the rule of an addition promised holds for the color the role ended up with, be it
  // the rule's or an override. A role that is missing was reported with the recipe.
  //
  // How far the colors of a set are from each other, and from those it keeps clear of, is the
  // library's own choice: that is a finding only where the program gave one of the colors, or
  // the distance. Of the rest there is a remark, unless two are one color to the eye: that is
  // not the set that was asked for.
  constexpr void examine_rule(const addition& each) noexcept {
    const rule& how = each.how;
    const int at = colors_.index(each.set ? each.who[0] : role{each.who.name});
    if (at < 0)
      return;
    const int count = each.set ? each.who.count : 1;
    const bool categories = how.how == rule::kind::categories;
    if (categories) {
      const place set{at, count < colors_.count - at ? count : colors_.count - at};
      const int before = out_.count + out_.more;
      examine_within(set, how.options.least_between(count),
                     how.options.for_everyone(count) ? sights::kinds : 1,
                     how.options.least_apart < 0);
      if (out_.count + out_.more == before)
        examine_crowded(set);
    }
    const int kinds = clear_kinds(how.options, count, avoided_by(how, colors_));
    for (int here = at; here < at + count && here < colors_.count; ++here) {
      const int member = colors_.who[here].member;
      if (categories && given(here))
        for (const role& avoided : how.avoid) {
          const named_colors named = colors_.meant(avoided, role::single, 0);
          for (int of = named.first; of < named.first + named.count; ++of)
            examine_apart(here, sights(colors_.value[here]), of, sights(colors_.value[of]),
                          kept_clear, kinds);
        }
      if (how.how == rule::kind::ink)
        if (const int on = colors_.index_for(how.from, member); on >= 0)
          examine_contrast(here, on, for_text.at(colors_.wanted));
      if (how.how == rule::kind::step)
        if (const int text = colors_.index_for(how.to, member); text >= 0)
          examine_contrast(text, here, for_text.at(colors_.wanted));
      for (const need& asked : how.needs) {
        const named_colors named = meant_by(each, asked.other, member);
        for (int other = named.first; other < named.first + named.count; ++other)
          examine_need(asked, here, other);
      }
    }
  }

  constexpr void examine_need(const need& asked, int here, int other) noexcept {
    switch (asked.what) {
    case need::kind::readable:
      examine_contrast(here, other, asked.contrast_at(colors_.wanted));
      break;
    case need::kind::carried:
      examine_contrast(other, here, asked.contrast_at(colors_.wanted));
      break;
    case need::kind::seen:
      examine_seen(here, other, asked.difference_in(colors_.shown));
      break;
    case need::kind::apart:
      examine_apart(here, sights(colors_.value[here]), other, sights(colors_.value[other]),
                    asked.least[0]);
      break;
    }
  }

  constexpr void examine(const requirement& each) noexcept {
    if (each.others.dropped)
      out_.add({.what = kind::too_long, .first = each.first});
    if (each.what == requirement::kind::order) {
      examine_order(each);
      return;
    }
    const place firsts = locate(each.first);
    if (each.what == requirement::kind::apart && each.others.count == 0)
      examine_within(firsts, each.distance);
    for (const role& other : each.others) {
      const place seconds = locate(other);
      for (int i = 0; i < firsts.count; ++i)
        for (int k = 0; k < seconds.count; ++k) {
          const int a = firsts.first + i, b = seconds.first + k;
          if (each.what == requirement::kind::contrast)
            examine_contrast(a, b, each.least.at(colors_.wanted));
          else if (each.what == requirement::kind::seen)
            examine_seen(a, b, each.distance);
          else if (a != b)
            examine_apart(a, sights(colors_.value[a]), b, sights(colors_.value[b]), each.distance);
        }
    }
  }

  // Each two of a set against each other, with the first `kinds` of the visions; or only those
  // two of which the program gave one.
  constexpr void examine_within(const place& set, double needed, int kinds = sights::kinds,
                                bool only_given = false) noexcept {
    bool chosen[palette::most]{}, any = !only_given;
    for (int i = 0; i < set.count && only_given; ++i)
      any = (chosen[i] = given(set.first + i)) || any;
    if (!any)
      return;
    sights seen[palette::most]{};
    for (int i = 0; i < set.count; ++i) {
      seen[i] = sights(colors_.value[set.first + i]);
      for (int k = 0; k < i; ++k)
        if (!only_given || chosen[i] || chosen[k])
          examine_apart(set.first + i, seen[i], set.first + k, seen[k], needed, kinds);
    }
  }

  // The first two members of a set that are one color to the eye.
  constexpr void examine_crowded(const place& set) noexcept {
    color::color<color::oklab, double> seen[palette::most]{};
    for (int i = 0; i < set.count; ++i) {
      seen[i] = colors_.value[set.first + i].template as<color::oklab>();
      for (int k = 0; k < i; ++k) {
        const double x = seen[i].c[0] - seen[k].c[0], y = seen[i].c[1] - seen[k].c[1],
                     z = seen[i].c[2] - seen[k].c[2], squared = x * x + y * y + z * z;
        if (squared >= one_color * one_color || exempt(set.first + i, set.first + k))
          continue;
        out_.add({.what = kind::crowded,
                  .first = colors_.who[set.first + i],
                  .second = colors_.who[set.first + k],
                  .first_color = colors_.value[set.first + i],
                  .second_color = colors_.value[set.first + k],
                  .got = fmath::sqrt(squared),
                  .needed = one_color});
        return;
      }
    }
  }

  constexpr void examine_contrast(int a, int b, double needed) noexcept {
    const Color first = colors_.value[a], second = colors_.value[b];
    const double of_light = contrast_of(light_of(first), light_of(second));
    if (has_contrast(first, second, needed, of_light) || exempt(a, b))
      return;
    const double got = rounded_by_screens<Color> ? contrast(first, second) : of_light;
    finding found{.what = kind::contrast,
                  .first = colors_.who[a],
                  .second = colors_.who[b],
                  .first_color = first,
                  .second_color = second,
                  .got = got,
                  .needed = needed};
    if constexpr (!EveryPair) {
      // For the color that the program gave: the other would follow it.
      found.for_second = given(b) && !given(a);
      const Color changed = found.for_second ? second : first;
      const Color kept = found.for_second ? first : second;
      found.suggestion = readable_shade(changed, std::span<const Color>(&kept, 1), needed);
      found.has_suggestion = contrast(found.suggestion, kept) >= needed;
    }
    out_.add(found);
  }

  constexpr void examine_seen(int a, int b, double needed) noexcept {
    const double got = difference(colors_.value[a], colors_.value[b]);
    if (got < needed && !exempt(a, b))
      out_.add({.what = kind::unseen,
                .first = colors_.who[a],
                .second = colors_.who[b],
                .first_color = colors_.value[a],
                .second_color = colors_.value[b],
                .got = got,
                .needed = needed});
  }

  constexpr void examine_apart(int a, const sights& first, int b, const sights& second,
                               double needed, int kinds = sights::kinds) noexcept {
    double got = 2;
    int who = 0;
    for (int i = 0; i < kinds; ++i)
      if (const double now = color::delta_e_ok(first.by[i], second.by[i]); now < got)
        got = now, who = i;
    if (got >= needed || exempt(a, b))
      return;
    out_.add({.what = kind::apart,
              .first = colors_.who[a],
              .second = colors_.who[b],
              .first_color = colors_.value[a],
              .second_color = colors_.value[b],
              .got = got,
              .needed = needed,
              .who = sights::each[who]});
  }

  constexpr void examine_order(const requirement& each) noexcept {
    int way = 0, before = -1;
    for (const role& name : each.others) {
      const int at = colors_.index(name);
      if (at < 0) {
        missing(name);
        return;
      }
      if (before >= 0) {
        const double rise = tone_of(colors_.value[at])[0] - tone_of(colors_.value[before])[0];
        const int now = rise > 0 ? 1 : (rise < 0 ? -1 : 0);
        if ((now == 0 || now == -way) && !exempt(before, at))
          disordered(before, at);
        if (way == 0)
          way = now;
      }
      before = at;
    }
  }

  const recipe& recipe_;
  const palette& colors_;
  report out_;
};

} // namespace vtr::theme::detail
