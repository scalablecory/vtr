// From a recipe to colors:
//
//   const theme::palette night = theme::derive(look, theme::dark);
//   if (const auto color = night.find(accent)) fill(color->pixel<b8g8r8x8>());
//
// derive goes through the rules in order: the library's, listed in core_rules below, then
// the recipe's additions. Each color is rounded to 8 bits before the next rule reads it, so a
// theme is the same whether a color was derived or given, on every compiler and processor.
//
// Same recipe, same version of the library, same colors. A new version may derive better
// ones; the CHANGELOG says so, and recipe::expect makes a program notice.
#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include <vtr/theme/categories.hpp>
#include <vtr/theme/harmony.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme {

// The colors of one theme, in the order they were derived.
struct palette {
  static constexpr int most = 192;

  role who[most]{};
  hex value[most]{};
  int count = 0;
  mode shown = mode::light;
  level wanted = level::standard;
  bool dropped = false; // the recipe has more colors than fit

  // The place of a role, or -1.
  [[nodiscard]] constexpr int index(const role& wanted_role) const noexcept {
    for (int i = 0; i < count; ++i)
      if (who[i].member == wanted_role.member && who[i].name == wanted_role.name)
        return i;
    return -1;
  }
  [[nodiscard]] constexpr std::optional<hex> find(const role& wanted_role) const noexcept {
    const int at = index(wanted_role);
    return at < 0 ? std::nullopt : std::optional(value[at]);
  }
  // The colors a name stands for: one for a role, all of them for a set, none for neither.
  [[nodiscard]] constexpr std::span<const hex> all(const role& name) const noexcept {
    if (const int at = index(name); at >= 0)
      return {value + at, 1};
    const int first = index(role{name.name, 0});
    if (first < 0 || name.member != role::single)
      return {};
    int end = first;
    while (end < count && who[end].name == name.name)
      ++end;
    return {value + first, static_cast<std::size_t>(end - first)};
  }
  // A number that differs when a color does (FNV-1a over the colors in order).
  [[nodiscard]] constexpr std::uint32_t fingerprint() const noexcept {
    std::uint32_t sum = 2166136261u;
    for (int i = 0; i < count; ++i)
      for (int shift = 16; shift >= 0; shift -= 8)
        sum = (sum ^ (value[i].code >> shift & 0xff)) * 16777619u;
    return sum == 0 ? 1 : sum; // 0 stands for "not given"
  }
};

namespace detail {
// One of the library's own rules.
struct core_rule {
  role who;
  rule how;
};

inline constexpr few_roles surfaces{roles::ground, roles::surface, roles::raised};
constexpr rule neutral(by_mode<double> lightness, by_mode<double> chroma) noexcept {
  rule out = fixed(by_mode<tone>{tone{lightness.in_light, chroma.in_light, 0},
                                 tone{lightness.in_dark, chroma.in_dark, 0}});
  out.from = roles::brand; // whose hue it takes
  return out;
}
constexpr rule status(double hue, by_mode<double> lightness, by_mode<double> chroma) noexcept {
  return fixed(by_mode<tone>{tone{lightness.in_light, chroma.in_light, hue},
                             tone{lightness.in_dark, chroma.in_dark, hue}})
      .clear_of(roles::brand)
      .seen_on(surfaces);
}
inline constexpr by_mode<double> tint{0.10, 0.16};
inline constexpr by_mode<double> hover{0.045, 0.05}, active{0.09, 0.10};
} // namespace detail

// The library's rules, in order. The recipe gives `brand` and `partner`, which come first.
inline constexpr detail::core_rule core_rules[] = {
    {roles::ground, detail::neutral({0.972, 0.165}, {0.006, 0.014})},
    {roles::surface, detail::neutral({0.988, 0.205}, {0.003, 0.016})},
    {roles::raised, detail::neutral({1.0, 0.25}, {0.0, 0.018})},
    {roles::text, detail::neutral({0.21, 0.955}, {0.025, 0.006})},
    {roles::text_soft, mix(roles::surface, roles::text, {0.74, 0.76})
                           .readable_on(detail::surfaces, for_text)},
    {roles::text_faint, mix(roles::surface, roles::text, {0.56, 0.56})
                            .readable_on(detail::surfaces, for_text)},
    {roles::disabled, mix(roles::surface, roles::text, {0.36, 0.36})},
    {roles::line, mix(roles::surface, roles::text, {0.12, 0.13})},
    {roles::outline, mix(roles::surface, roles::text, {0.42, 0.42})
                         .readable_on(detail::surfaces, for_marks)},

    {roles::accent, like(roles::brand).seen_on(detail::surfaces)},
    {roles::on_accent, ink_on(roles::accent)},
    {roles::accent_hover, step(roles::accent, roles::on_accent, detail::hover)},
    {roles::accent_active, step(roles::accent, roles::on_accent, detail::active)},
    {roles::accent_tint, mix(roles::surface, roles::accent, detail::tint)},
    {roles::accent_text, like(roles::accent)
                             .readable_on({roles::ground, roles::surface, roles::raised,
                                           roles::accent_tint})},
    {roles::second, like(roles::partner).seen_on(detail::surfaces)},
    {roles::on_second, ink_on(roles::second)},
    {roles::second_hover, step(roles::second, roles::on_second, detail::hover)},
    {roles::second_active, step(roles::second, roles::on_second, detail::active)},
    {roles::second_tint, mix(roles::surface, roles::second, detail::tint)},
    {roles::second_text, like(roles::second)
                             .readable_on({roles::ground, roles::surface, roles::raised,
                                           roles::second_tint})},
    {roles::focus, like(roles::accent).readable_on(detail::surfaces, for_marks)},

    {roles::success, detail::status(150, {0.55, 0.69}, {0.14, 0.16})},
    {roles::on_success, ink_on(roles::success)},
    {roles::success_tint, mix(roles::surface, roles::success, detail::tint)},
    {roles::success_text, like(roles::success)
                              .readable_on({roles::ground, roles::surface, roles::raised,
                                            roles::success_tint})},
    {roles::warning, detail::status(78, {0.80, 0.83}, {0.16, 0.155})},
    {roles::on_warning, ink_on(roles::warning)},
    {roles::warning_tint, mix(roles::surface, roles::warning, {0.16, 0.16})},
    {roles::warning_text, like(roles::warning)
                              .readable_on({roles::ground, roles::surface, roles::raised,
                                            roles::warning_tint})},
    {roles::danger,
     detail::status(26, {0.475, 0.57}, {0.19, 0.21})
         .clear_of({roles::brand, roles::warning})
         .apart_from({roles::success, roles::warning}, 0.055)},
    {roles::on_danger, ink_on(roles::danger)},
    {roles::danger_hover, step(roles::danger, roles::on_danger, detail::hover)},
    {roles::danger_active, step(roles::danger, roles::on_danger, detail::active)},
    {roles::danger_tint, mix(roles::surface, roles::danger, detail::tint)},
    {roles::danger_text, like(roles::danger)
                             .readable_on({roles::ground, roles::surface, roles::raised,
                                           roles::danger_tint})},
    {roles::info, detail::status(245, {0.55, 0.70}, {0.13, 0.13})},
    {roles::on_info, ink_on(roles::info)},
    {roles::info_tint, mix(roles::surface, roles::info, detail::tint)},
    {roles::info_text, like(roles::info)
                           .readable_on({roles::ground, roles::surface, roles::raised,
                                         roles::info_tint})},
};

namespace detail {

// Derives one theme, a part at a time: a compiler counts the steps of each constant
// expression, and checked.hpp gives every part an expression of its own.
class derivation {
public:
  static constexpr int core_parts = 3;

  static constexpr int parts(const recipe& from) noexcept {
    return core_parts + from.additions.count;
  }

  constexpr derivation(const recipe& from, mode which) noexcept : recipe_(from) {
    out_.shown = which;
    out_.wanted = from.wanted;
  }
  // Goes on from the parts before.
  constexpr derivation(const recipe& from, const palette& so_far) noexcept
      : recipe_(from), out_(so_far) {}

  constexpr const palette& run(int part) noexcept {
    if (part >= core_parts) {
      add(recipe_.additions.items[part - core_parts]);
      return out_;
    }
    if (part == 0) {
      put(roles::brand, recipe_.seed.value);
      put(roles::partner, recipe_.has_second ? recipe_.second_seed.value : partner());
    }
    constexpr int rules = static_cast<int>(sizeof core_rules / sizeof core_rules[0]);
    for (int i = rules * part / core_parts; i < rules * (part + 1) / core_parts; ++i)
      put(core_rules[i].who, color(core_rules[i].how, role::single));
    return out_;
  }

private:
  constexpr void add(const addition& each) noexcept {
    if (!each.set)
      put(role{each.who.name}, color(each.how, role::single));
    else if (each.how.how == rule::kind::categories)
      put_categories(each);
    else
      for (int i = 0; i < each.who.count; ++i)
        put(each.who[i], color(each.how, i));
  }

  constexpr double turn() const noexcept {
    switch (recipe_.turn) {
    case harmony::analogous:
      return 40;
    case harmony::triad:
      return 120;
    case harmony::split_complement:
      return 150;
    case harmony::complement:
      break;
    }
    return 180;
  }

  // The color of a role that a rule names; for member `member` of a set, its own member of
  // the named set. A name that no color has yet is black, and the check reports it.
  constexpr hex read(const role& name, int member) const noexcept {
    int at = out_.index(name);
    if (at < 0 && name.member == role::single)
      at = out_.index(role{name.name, member});
    return at < 0 ? hex{} : out_.value[at];
  }

  constexpr void put(const role& who, hex value) noexcept {
    if (out_.count == palette::most) {
      out_.dropped = true;
      return;
    }
    const int now = static_cast<int>(out_.shown);
    const replacement* best = nullptr;
    for (const replacement& each : recipe_.replacements)
      if (each.in[now] && each.who == who && (best == nullptr || !each.in[1 - now]))
        best = &each;
    out_.who[out_.count] = who;
    out_.value[out_.count++] = best != nullptr ? best->color.value : value;
  }

  constexpr hex color(const rule& how, int member) const noexcept {
    return grounded(how, base(how, member), member);
  }

  // The color before `readable_on` and `seen_on`.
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
    case rule::kind::categories: // a set, placed by put_categories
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
    double part = brand[1] < full_strength ? brand[1] / full_strength : 1.0;
    if (const double off = hue_distance(brand[2], 110); off < 45)
      part *= 0.35 + 0.65 * off / 45;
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

  // The partner found from the brand color: its hue turned, and its lightness brought near to
  // where the new hue is strongest, since the partner of a yellow is a blue, not a pale one.
  constexpr hex partner() const noexcept {
    const tone from = tone_of(recipe_.seed.value);
    if (from[1] == 0)
      return recipe_.seed.value;
    const double hue = from[2] + turn();
    double strongest = 0.5, chroma = 0;
    for (double lightness = 0.5; lightness < 0.86; lightness += 0.05)
      if (const double now = color::max_chroma<color::srgb>(lightness, hue); now > chroma)
        chroma = now, strongest = lightness;
    constexpr double kept = 0.35; // of the brand's own lightness
    return fitted({strongest + (from[0] - strongest) * kept, from[1], hue});
  }

  constexpr hex grounded(const rule& how, hex start, int member) const noexcept {
    if (how.grounds.count == 0 && how.unlike.count == 0)
      return start;
    hex grounds[few_roles::most]{};
    color::color<color::oklab, double> seen[few_roles::most]{};
    int count = 0;
    for (const role& each : how.grounds) {
      grounds[count] = read(each, member);
      seen[count] = grounds[count].as<color::oklab>();
      ++count;
    }
    sights unlike[few_roles::most]{};
    int others = 0;
    for (const role& each : how.unlike)
      unlike[others++] = sights(read(each, member));

    const lit_grounds lit({grounds, static_cast<std::size_t>(count)});
    double difference = how.difference[out_.shown];
    constexpr double grey = 0.05, for_grey = 0.5; // of chroma; of difference, at none
    if (const double chroma = tone_of(start)[1]; difference > 0 && chroma < grey)
      difference = for_grey + (difference - for_grey) * chroma / grey;
    const double text_needed = for_text.at(out_.wanted);

    return nearest_shade(start, lit.roomier_end(), [&](hex value) {
      const double light = luminance(value);
      if (difference > 0) {
        const auto place = value.as<color::oklab>();
        for (int i = 0; i < count; ++i)
          if (color::delta_e_ok(place, seen[i]) < difference)
            return false;
        // Some text must be readable on it.
        if (color::contrast_of_luminance(light, 1) < text_needed &&
            color::contrast_of_luminance(light, 0) < text_needed)
          return false;
      } else if (lit.contrast_of(light) < how.contrast.at(out_.wanted)) {
        return false;
      }
      if (others == 0)
        return true;
      const sights here(value);
      for (int i = 0; i < others; ++i)
        if (least_distance(here, unlike[i]) < how.distance)
          return false;
      return true;
    });
  }

  constexpr void put_categories(const addition& set) noexcept {
    hex found[palette::most]{};
    hex avoid[few_roles::most]{};
    int count = 0;
    for (const role& each : set.how.avoid)
      avoid[count++] = read(each, role::single);
    constexpr by_mode<double> usual_lightness{0.62, 0.74};
    category_options options = set.how.options.settled_for(
        set.who.count, usual_lightness[out_.shown], tone_of(out_.value[0])[2]);
    if (set.how.grounds.count > 0) {
      hex grounds[few_roles::most]{};
      int given = 0;
      for (const role& each : set.how.grounds)
        grounds[given++] = read(each, role::single);
      options = settled(options, lit_grounds({grounds, static_cast<std::size_t>(given)}),
                        set.how.contrast.at(out_.wanted));
    }
    const int size = set.who.count < palette::most ? set.who.count : palette::most;
    categorize({found, static_cast<std::size_t>(size)}, options,
               {avoid, static_cast<std::size_t>(count)});
    for (int i = 0; i < set.who.count; ++i)
      put(set.who[i], i < size ? found[i] : hex{});
  }

  const recipe& recipe_;
  palette out_{};
};

} // namespace detail

// The colors of a recipe in one mode. It always gives a theme; whether that theme is any good
// is what check (check.hpp) says.
[[nodiscard]] constexpr palette derive(const recipe& from, mode which) noexcept {
  detail::derivation work(from, which);
  for (int part = 0; part + 1 < detail::derivation::parts(from); ++part)
    work.run(part);
  return work.run(detail::derivation::parts(from) - 1);
}

} // namespace vtr::theme
