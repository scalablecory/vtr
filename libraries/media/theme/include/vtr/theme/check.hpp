// Whether a theme holds together, as values. The compile-time side (checked.hpp) prints the
// same findings as an error; an editor shows them while a person drags a color.
//
//   const theme::palette now = theme::derive(look, theme::dark);
//   const theme::report found = theme::check(look, now);
//   for (const theme::finding& each : found)
//     show(theme::describe(each).view());
//   // text-soft #8a8f98 on raised #ffffff: contrast 3.24, needs 4.5; #6f747c has it
//
// What is checked, beside the recipe's own requirements and what its rules promise
// (readable_on, apart_from, and that a set of categories can be told apart):
// - contrast by WCAG 2.2: text on everything it lies on at 4.5, outlines and the focus ring
//   at 3 (criteria 1.4.3 and 1.4.11), 7 and 4.5 at level::high;
// - that the fills of success, warning and danger can be told apart in Oklab with normal
//   vision and in the protan, deutan and tritan simulations of vision.hpp;
// - that the surfaces rise, or fall, in lightness from the ground up;
// - that every given color is one sRGB has;
// - that the recipe itself makes sense: names that exist, no role given twice.
#pragma once

#include <cstddef>
#include <string_view>

#include <vtr/charconv/integer.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/requirement.hpp>

namespace vtr::theme {

// The library's own requirements.
inline constexpr requirement core_requirements[] = {
    in_order(detail::surfaces),
    contrast(roles::text, detail::surfaces),
    contrast(roles::text_soft, detail::surfaces),
    contrast(roles::text_faint, detail::surfaces),
    contrast(roles::outline, detail::surfaces, for_marks),
    contrast(roles::focus, detail::surfaces, for_marks),
    contrast(roles::on_accent, {roles::accent, roles::accent_hover, roles::accent_active}),
    contrast(roles::accent_text, detail::surfaces),
    contrast(roles::accent_text, roles::accent_tint),
    contrast(roles::on_second, {roles::second, roles::second_hover, roles::second_active}),
    contrast(roles::second_text, detail::surfaces),
    contrast(roles::second_text, roles::second_tint),
    contrast(roles::on_success, roles::success),
    contrast(roles::success_text, detail::surfaces),
    contrast(roles::success_text, roles::success_tint),
    contrast(roles::on_warning, roles::warning),
    contrast(roles::warning_text, detail::surfaces),
    contrast(roles::warning_text, roles::warning_tint),
    contrast(roles::on_danger, {roles::danger, roles::danger_hover, roles::danger_active}),
    contrast(roles::danger_text, detail::surfaces),
    contrast(roles::danger_text, roles::danger_tint),
    contrast(roles::on_info, roles::info),
    contrast(roles::info_text, detail::surfaces),
    contrast(roles::info_text, roles::info_tint),
    apart(roles::success, {roles::warning, roles::danger}, 0.05),
    apart(roles::warning, roles::danger, 0.05),
};

// One thing wrong with a theme.
struct finding {
  enum class kind {
    contrast,     // `first` on `second`: `got` is below `needed`
    apart,        // `first` and `second` look alike to `who`
    order,        // `second` breaks the run of lightness after `first`
    outside,      // `first` was given a color sRGB does not have; `suggestion` is the nearest
    unknown_role, // `first` is named by an override, a rule or a requirement and is no role
    given_twice,  // `first` has two overrides for one mode, or is added under a name in use
    too_long,     // the recipe has more additions, overrides or roles than fit
    changed,      // the fingerprint is not the expected one
  };

  kind what = kind::contrast;
  role first{}, second{};
  hex first_color{}, second_color{};
  double got = 0, needed = 0;
  vision who = vision::normal;
  bool has_suggestion = false;
  hex suggestion{}; // for `first`: the nearest shade that satisfies this one check
  std::uint32_t fingerprint = 0; // of a theme that changed
};

// The findings of one theme.
struct report {
  static constexpr int most = 48;

  finding items[most]{};
  int count = 0;
  int more = 0; // findings beyond those kept

  [[nodiscard]] constexpr bool ok() const noexcept { return count == 0; }
  [[nodiscard]] constexpr const finding* begin() const noexcept { return items; }
  [[nodiscard]] constexpr const finding* end() const noexcept { return items + count; }

  constexpr void add(const finding& found) noexcept {
    if (count == most)
      ++more;
    else
      items[count++] = found;
  }
};

namespace detail {

// Checks one theme, a part at a time as derivation does: the library's requirements first,
// then each of the recipe's.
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
    if (const int own = part - core_parts; own >= recipe_.additions.count) {
      examine(recipe_.requirements.items[own - recipe_.additions.count]);
      return out_;
    } else if (own >= 0) {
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
    if (const int at = colors_.index(name); at >= 0)
      return {at, 1};
    const int size = static_cast<int>(colors_.all(name).size());
    if (size > 0)
      return {colors_.index(role{name.name, 0}), size};
    out_.add({.what = kind::unknown_role, .first = name});
    return {};
  }
  constexpr void known(const role& name) noexcept { (void)locate(name); }
  constexpr void known(const few_roles& names) noexcept {
    for (const role& each : names)
      known(each);
    if (names.dropped)
      out_.add({.what = kind::too_long, .first = names.list[0]});
  }

  constexpr void examine_recipe() noexcept {
    if (recipe_.seed.outside)
      outside(roles::brand, recipe_.seed.value);
    if (recipe_.has_second && recipe_.second_seed.outside)
      outside(roles::partner, recipe_.second_seed.value);
    if (recipe_.additions.dropped + recipe_.replacements.dropped + recipe_.requirements.dropped +
                recipe_.exemptions.dropped > 0 || colors_.dropped)
      out_.add({.what = kind::too_long, .first = roles::brand});
    const int now = static_cast<int>(colors_.shown);
    for (int i = 0; i < recipe_.replacements.count; ++i) {
      const replacement& each = recipe_.replacements.items[i];
      if (!each.in[now])
        continue;
      if (colors_.index(each.who) < 0)
        out_.add({.what = kind::unknown_role, .first = each.who});
      if (each.color.outside)
        outside(each.who, each.color.value);
      for (int k = 0; k < i; ++k)
        if (const replacement& other = recipe_.replacements.items[k];
            other.who == each.who && other.in[0] == each.in[0] && other.in[1] == each.in[1])
          out_.add({.what = kind::given_twice, .first = each.who});
    }
    for (int i = 0; i < recipe_.additions.count; ++i)
      examine_addition(i);
    for (const exemption& each : recipe_.exemptions) {
      known(each.first);
      known(each.second);
    }
    if (const std::uint32_t wanted = recipe_.expected[colors_.shown]; wanted != 0)
      if (const std::uint32_t got = colors_.fingerprint(); got != wanted)
        out_.add({.what = kind::changed, .first = roles::brand, .fingerprint = got});
  }

  constexpr void examine_addition(int which) noexcept {
    const addition& each = recipe_.additions.items[which];
    const role first = each.set ? each.who[0] : role{each.who.name};
    const int at = colors_.index(first);
    if (at < 0)
      return; // did not fit: reported as too long
    for (int i = 0; i < at; ++i)
      if (colors_.who[i].name == each.who.name) {
        out_.add({.what = kind::given_twice, .first = role{each.who.name}});
        return;
      }
    // What a rule reads must come before it.
    const auto earlier = [&](const role& name) {
      if (name.name.empty())
        return;
      int found = colors_.index(name);
      if (found < 0 && name.member == role::single)
        found = colors_.index(role{name.name, each.who.count - 1});
      if (found < 0 || found >= at)
        out_.add({.what = kind::unknown_role, .first = name});
    };
    earlier(each.how.from);
    earlier(each.how.to);
    for (const role& name : each.how.grounds)
      earlier(name);
    for (const role& name : each.how.avoid)
      earlier(name);
    for (const role& name : each.how.unlike)
      earlier(name);
    if (each.how.grounds.dropped || each.how.avoid.dropped || each.how.unlike.dropped)
      out_.add({.what = kind::too_long, .first = first});
  }

  constexpr void outside(const role& who, hex nearest) noexcept {
    out_.add({.what = kind::outside, .first = who, .has_suggestion = true, .suggestion = nearest});
  }

  constexpr bool exempt(int first, int second) const noexcept {
    const auto names = [&](const role& name, int at) {
      const role& real = colors_.who[at];
      return name.name == real.name &&
             (name.member == role::single || name.member == real.member);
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
    const auto place_of = [&](const role& name, int member) {
      const int one = colors_.index(name);
      return one >= 0 || name.member != role::single ? one
                                                     : colors_.index(role{name.name, member});
    };
    const int count = each.set ? each.who.count : 1;
    const bool set_of_equals = each.set && how.how == rule::kind::categories;
    sights seen[palette::most]{};
    for (int i = 0; i < count && at + i < colors_.count; ++i) {
      const int here = at + i, member = colors_.who[here].member;
      if (how.difference[colors_.shown] == 0)
        for (const role& ground : how.grounds)
          if (const int on = place_of(ground, member); on >= 0)
            examine_contrast(here, on, how.contrast.at(colors_.wanted));
      if (!set_of_equals && how.unlike.count == 0)
        continue;
      seen[i] = sights(colors_.value[here]);
      for (const role& other : how.unlike)
        if (const int of = place_of(other, member); of >= 0)
          examine_apart(here, seen[i], of, sights(colors_.value[of]), how.distance);
      for (int k = 0; set_of_equals && k < i; ++k)
        examine_apart(here, seen[i], at + k, seen[k], how.options.least_apart);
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
    if (each.what == requirement::kind::apart && each.others.count == 0) {
      sights seen[palette::most]{};
      for (int i = 0; i < firsts.count; ++i) {
        seen[i] = sights(colors_.value[firsts.first + i]);
        for (int k = 0; k < i; ++k)
          examine_apart(firsts.first + i, seen[i], firsts.first + k, seen[k], each.distance);
      }
    }
    for (const role& other : each.others) {
      const place seconds = locate(other);
      for (int i = 0; i < firsts.count; ++i)
        for (int k = 0; k < seconds.count; ++k) {
          const int a = firsts.first + i, b = seconds.first + k;
          if (each.what == requirement::kind::contrast)
            examine_contrast(a, b, each.least.at(colors_.wanted));
          else if (a != b)
            examine_apart(a, sights(colors_.value[a]), b, sights(colors_.value[b]), each.distance);
        }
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

  constexpr void examine_apart(int a, const sights& first, int b, const sights& second,
                               double needed) noexcept {
    if (exempt(a, b))
      return;
    finding found{.what = kind::apart,
                  .first = colors_.who[a],
                  .second = colors_.who[b],
                  .first_color = colors_.value[a],
                  .second_color = colors_.value[b],
                  .got = 2,
                  .needed = needed};
    for (int i = 0; i < sights::kinds; ++i)
      if (const double now = color::delta_e_ok(first.by[i], second.by[i]); now < found.got)
        found.got = now, found.who = sights::each[i];
    if (found.got < needed)
      out_.add(found);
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

} // namespace detail

// Everything wrong with a theme; nothing when it is fine. `colors` is what derive gave for
// `from`.
[[nodiscard]] constexpr report check(const recipe& from, const palette& colors) noexcept {
  detail::examination work(from, colors);
  for (int part = 0; part + 1 < detail::examination::parts(from); ++part)
    work.run(part);
  return work.run(detail::examination::parts(from) - 1);
}

// Text of a bounded length, held by value. What does not fit is cut off.
template <std::size_t Most>
struct bounded_text {
  char text[Most]{};
  std::size_t length = 0;

  [[nodiscard]] constexpr const char* data() const noexcept { return text; }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return length; }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {text, length}; }

  constexpr bounded_text& add(std::string_view words) noexcept {
    for (const char c : words)
      if (length < Most)
        text[length++] = c;
    return *this;
  }
  constexpr bounded_text& add_number(std::uint64_t number, std::size_t digits = 1) noexcept {
    char buffer[20]{};
    return add({buffer, charconv::format_integer(number, buffer, digits)});
  }
  // To two or three decimals, cut and not rounded: 4.499 must not read as 4.50.
  constexpr bounded_text& add_decimal(double number, int decimals = 2) noexcept {
    std::uint64_t scale = 1;
    for (int i = 0; i < decimals; ++i)
      scale *= 10;
    const auto scaled = static_cast<std::uint64_t>(number * static_cast<double>(scale) + 1e-9);
    add_number(scaled / scale).add(".");
    return add_number(scaled % scale, static_cast<std::size_t>(decimals));
  }
  // "lane-3": the name a style sheet has.
  constexpr bounded_text& add_role(const role& who) noexcept {
    add(who.name);
    return who.member < 0 ? *this : add("-").add_number(static_cast<std::uint64_t>(who.member));
  }
};

// One finding in a line: both roles, their colors and the numbers.
[[nodiscard]] constexpr bounded_text<240> describe(const finding& found) noexcept {
  using kind = finding::kind;
  bounded_text<240> out;
  const auto name = [&out](const role& who, hex color) {
    out.add_role(who).add(" ").add(color.css());
  };
  switch (found.what) {
  case kind::contrast:
    name(found.first, found.first_color);
    out.add(" on ");
    name(found.second, found.second_color);
    out.add(": contrast ").add_decimal(found.got).add(", needs ").add_decimal(found.needed, 1);
    if (found.has_suggestion)
      out.add("; ").add(found.suggestion.css()).add(" has it");
    break;
  case kind::apart:
    name(found.first, found.first_color);
    out.add(" and ");
    name(found.second, found.second_color);
    out.add(" look alike");
    if (found.who != vision::normal)
      out.add(found.who == vision::protan
                  ? " to protan vision"
                  : (found.who == vision::deutan ? " to deutan vision" : " to tritan vision"));
    out.add(": ").add_decimal(found.got, 3).add(" apart, needs ").add_decimal(found.needed, 3);
    break;
  case kind::order:
    name(found.second, found.second_color);
    out.add(" breaks the order of lightness after ");
    name(found.first, found.first_color);
    break;
  case kind::outside:
    out.add_role(found.first).add(": sRGB does not have this color; the nearest is ");
    out.add(found.suggestion.css());
    break;
  case kind::unknown_role:
    out.add("no role \"").add_role(found.first).add("\" at the place where it is named");
    break;
  case kind::given_twice:
    out.add_role(found.first).add(" is given twice");
    break;
  case kind::too_long:
    out.add_role(found.first).add(": the recipe names more than fit in one list");
    break;
  case kind::changed: {
    char digits[10]{};
    out.add("the colors are not those this recipe was saved with; to accept them, expect 0x");
    out.add({digits, charconv::format_hex(found.fingerprint, digits, 8)});
    break;
  }
  }
  return out;
}

} // namespace vtr::theme
