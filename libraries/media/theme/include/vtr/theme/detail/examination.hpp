// How check.hpp's `check` goes through a recipe and the colors derived from it.
#pragma once

#include <string_view>

#include <vtr/theme/core_rules.hpp>
#include <vtr/theme/detail/category_search.hpp>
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

// Checks one theme, a part at a time as derivation does: the recipe and the library's
// requirements, then what the rule of each addition promises, then the recipe's own
// requirements. The recipe and the palette must outlive the object.
class examination {
public:
  static constexpr int core_parts = 2;

  static constexpr int parts(const recipe& from) noexcept {
    return core_parts + from.additions.count + from.requirements.count;
  }

  constexpr examination(const recipe& from, const palette& colors) noexcept
      : recipe_(from), colors_(colors), out_() {}
  // `so_far` is what the parts before found.
  constexpr examination(const recipe& from, const palette& colors, const report& so_far) noexcept
      : recipe_(from), colors_(colors), out_(so_far) {}

  constexpr const report& run(int part) noexcept {
    const int own = part - core_parts;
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
    for (int i = all * part / core_parts; i < all * (part + 1) / core_parts; ++i)
      examine(core_requirements[i]);
    return out_;
  }

private:
  using kind = finding::kind;

  // A span of the palette: one role, or the members of a set.
  struct place {
    int first = 0, count = 0;
  };
  constexpr place locate(const role& name) noexcept {
    const int at = colors_.index_for(name, 0);
    if (at >= 0)
      return {at, static_cast<int>(colors_.all(name).size())};
    out_.add({.what = kind::unknown_role, .first = name});
    return {};
  }

  constexpr void examine_recipe() noexcept {
    if (recipe_.seed.outside)
      outside(roles::brand, recipe_.seed.value);
    if (recipe_.has_second && recipe_.second_seed.outside)
      outside(roles::partner, recipe_.second_seed.value);
    if (recipe_.additions.dropped > 0 || recipe_.replacements.dropped > 0 ||
        recipe_.requirements.dropped > 0 || recipe_.exemptions.dropped > 0 || colors_.dropped)
      out_.add({.what = kind::too_long, .first = roles::brand});
    for (int i = 0; i < recipe_.replacements.count; ++i)
      examine_replacement(i);
    for (const addition& each : recipe_.additions)
      examine_addition(each);
    for (const exemption& each : recipe_.exemptions) {
      (void)locate(each.first);
      (void)locate(each.second);
    }
  }

  constexpr void examine_replacement(int which) noexcept {
    const replacement& each = recipe_.replacements.items[which];
    if (!each.in[static_cast<int>(colors_.shown)])
      return;
    if (colors_.index(each.who) < 0)
      out_.add({.what = kind::unknown_role, .first = each.who});
    if (each.color.outside)
      outside(each.who, each.color.value);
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
        out_.add({.what = kind::unknown_role, .first = name});
    };
    earlier(each.how.from);
    earlier(each.how.to);
    for (const role& name : each.how.avoid)
      earlier(name);
    for (const need& asked : each.how.needs)
      earlier(asked.other);
    if (each.how.avoid.dropped || each.how.needs.dropped > 0)
      out_.add({.what = kind::too_long, .first = first});
  }

  constexpr void outside(const role& who, hex nearest) noexcept {
    out_.add({.what = kind::outside, .first = who, .has_suggestion = true, .suggestion = nearest});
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

  // What the rule of an addition promised holds for the color the role ended up with, be it
  // the rule's or an override. A role that is missing was reported with the recipe.
  constexpr void examine_rule(const addition& each) noexcept {
    const rule& how = each.how;
    const int at = colors_.index(each.set ? each.who[0] : role{each.who.name});
    if (at < 0)
      return;
    const int count = each.set ? each.who.count : 1;
    const bool categories = how.how == rule::kind::categories;
    if (categories)
      examine_within({at, count < colors_.count - at ? count : colors_.count - at},
                     how.options.least_between(count),
                     how.options.for_everyone(count) ? sights::kinds : 1);
    for (int here = at; here < at + count && here < colors_.count; ++here) {
      const int member = colors_.who[here].member;
      if (categories)
        for (const role& avoided : how.avoid)
          if (const int of = colors_.index_for(avoided, member); of >= 0)
            examine_apart(here, sights(colors_.value[here]), of, sights(colors_.value[of]),
                          kept_clear, clear_kinds(how.options, count, how.avoid.count));
      if (how.how == rule::kind::ink)
        if (const int on = colors_.index_for(how.from, member); on >= 0)
          examine_contrast(here, on, for_text.at(colors_.wanted));
      if (how.how == rule::kind::step)
        if (const int text = colors_.index_for(how.to, member); text >= 0)
          examine_contrast(text, here, for_text.at(colors_.wanted));
      for (const need& asked : how.needs)
        if (const int other = colors_.index_for(asked.other, member); other >= 0)
          examine_need(asked, here, other);
    }
  }

  constexpr void examine_need(const need& asked, int here, int other) noexcept {
    switch (asked.what) {
    case need::kind::readable:
      examine_contrast(here, other, asked.contrast_at(colors_.wanted));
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

  // Each two of a set against each other, with the first `kinds` of the visions.
  constexpr void examine_within(const place& set, double needed,
                                int kinds = sights::kinds) noexcept {
    sights seen[palette::most]{};
    for (int i = 0; i < set.count; ++i) {
      seen[i] = sights(colors_.value[set.first + i]);
      for (int k = 0; k < i; ++k)
        examine_apart(set.first + i, seen[i], set.first + k, seen[k], needed, kinds);
    }
  }

  constexpr void examine_contrast(int a, int b, double needed) noexcept {
    const hex first = colors_.value[a], second = colors_.value[b];
    const double got = contrast(first, second);
    if (got >= needed || exempt(a, b))
      return;
    finding found{.what = kind::contrast,
                  .first = colors_.who[a],
                  .second = colors_.who[b],
                  .first_color = first,
                  .second_color = second,
                  .got = got,
                  .needed = needed};
    found.suggestion = readable(first, second, needed);
    found.has_suggestion = contrast(found.suggestion, second) >= needed;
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
        out_.add({.what = kind::unknown_role, .first = name});
        return;
      }
      if (before >= 0) {
        const double rise = tone_of(colors_.value[at])[0] - tone_of(colors_.value[before])[0];
        const int now = rise > 0 ? 1 : (rise < 0 ? -1 : 0);
        if ((now == 0 || now == -way) && !exempt(before, at))
          out_.add({.what = kind::order,
                    .first = colors_.who[before],
                    .second = name,
                    .first_color = colors_.value[before],
                    .second_color = colors_.value[at]});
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
