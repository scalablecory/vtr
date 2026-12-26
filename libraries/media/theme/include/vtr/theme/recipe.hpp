// A recipe: what a person decides about a theme. The rest is derived from it.
//
//   inline constexpr theme::recipe look =
//       theme::from(0x6d28d9)                                  // the brand color
//           .partner(theme::harmony::analogous)                // or a second color
//           .third()                                           // and a third; most need none
//           .with(danger, 0xb00020)                            // this one, exactly
//           .add(track, theme::mix(surface, text, 0.1)         // a role of my own
//                           .carries({text, accent_text}))     // and the text that lies on it
//           .require(theme::apart(accent, second, 0.05))       // what else must hold
//           .exempt(disabled, raised);                         // this pair, on purpose
//
// One recipe serves a light and a dark theme. It is a plain value: each call returns a copy
// with one thing added, and the order of the calls matters only for `add`, whose rules may
// name only roles that come before them.
//
// Overrides (`with`):
// - an overridden role has the color given, always; a rule that reads the role follows it;
// - of `ground`, `surface` and `raised`, those not given take their place around the given one:
//   on a white page the cards and menus are white, on a dark one they are each a little lighter;
// - `success`, `warning`, `danger` and `info` make room for the one that is given;
// - what else is derived earlier, or from something else, stays as it is;
// - the color is checked like any other and never adjusted.
#pragma once

#include <cstdint>

#include <vtr/theme/given.hpp>
#include <vtr/theme/harmony.hpp>
#include <vtr/theme/requirement.hpp>
#include <vtr/theme/role.hpp>
#include <vtr/theme/rule.hpp>

namespace vtr::theme {

// Where the partner of the brand color lies on the wheel. The first three have two, and the
// second color of a theme is the first of them, as in triad(brand)[0]; the other one is its
// third color, when it asks for one. A partner is moved aside when it would be a red like that
// of `danger`.
enum class harmony { analogous, triad, split_complement, complement };

// How far round the wheel that is.
[[nodiscard]] constexpr double degrees_of(harmony where) noexcept {
  switch (where) {
  case harmony::analogous:
    return neighbour_degrees;
  case harmony::triad:
    return 120;
  case harmony::split_complement:
    return 180 - neighbour_degrees;
  case harmony::complement:
    break;
  }
  return 180;
}
// Whether a harmony has another partner, as in triad(brand)[1], and how far round the wheel that
// one is, the same way. A complement stands alone.
[[nodiscard]] constexpr bool has_other_partner(harmony where) noexcept {
  return where != harmony::complement;
}
[[nodiscard]] constexpr double degrees_of_other(harmony where) noexcept {
  return 360 - degrees_of(where);
}

// Where the third color of a theme comes from, if it has one.
enum class third_color { none, found, given };

// A role of the program's own, or a set of them, and its rule.
struct addition {
  role_set who{"", 1};
  bool set = false; // `who` is a set, not the one role of its name
  rule how{};
};

// A color put in the place of a rule, in one mode or in both.
struct replacement {
  role who{};
  given_color color{};
  bool in[2]{}; // indexed by mode
};

// A pair that is not checked.
struct exemption {
  role first{}, second{};
};

// See the top of this file. The members are for code that shows or edits a recipe; a program
// uses the functions.
struct recipe {
  given_color seed{};
  given_color second_seed{};
  bool has_second = false;
  harmony turn = harmony::split_complement; // when there is no second seed
  third_color third_from = third_color::none;
  given_color third_seed{}; // when third_from is `given`
  level wanted = level::standard;
  bounded_list<addition, 32> additions{};
  bounded_list<replacement, 96> replacements{};
  bounded_list<requirement, 32> requirements{};
  bounded_list<exemption, 32> exemptions{};
  std::uint32_t expected = 0; // the fingerprint of the seeds when it was saved; 0 for none
  bool without_remarks = false;

  // The color put in the place of a role's rule, or null.
  [[nodiscard]] constexpr const replacement* replacement_of(role who, mode shown) const noexcept {
    const int now = static_cast<int>(shown);
    const replacement* best = nullptr;
    for (const replacement& each : replacements)
      if (each.in[now] && each.who == who && (best == nullptr || !each.in[1 - now]))
        best = &each;
    return best;
  }
  // Whether exactly this pair of roles is left unchecked.
  [[nodiscard]] constexpr bool exempts(role first, role second) const noexcept {
    for (const exemption& each : exemptions)
      if ((each.first == first && each.second == second) ||
          (each.first == second && each.second == first))
        return true;
    return false;
  }
  // The widest screens that this theme has colors of their own for: the first gamut with every
  // color that was given. One that no screen has is the check's to refuse.
  [[nodiscard]] constexpr gamut widest() const noexcept {
    gamut out = seed.widest;
    const auto also = [&](const given_color& each) {
      if (each.widest > out)
        out = each.widest;
    };
    if (has_second)
      also(second_seed);
    if (third_from == third_color::given)
      also(third_seed);
    for (const replacement& each : replacements)
      also(each.color);
    return out == gamut::none ? gamut::rec2020 : out;
  }
  // Whether the theme has a third color: not when one is to be found and the harmony has none,
  // which the check refuses.
  [[nodiscard]] constexpr bool has_third() const noexcept {
    return third_from == third_color::given ||
           (third_from == third_color::found && (has_second || has_other_partner(turn)));
  }
  // What the library's own colors come from: the seeds, the partners and the contrast level.
  [[nodiscard]] constexpr recipe seeds_only() const noexcept {
    recipe out;
    out.seed = seed;
    out.second_seed = second_seed;
    out.has_second = has_second;
    out.turn = turn;
    out.third_from = third_from;
    out.third_seed = third_seed;
    out.wanted = wanted;
    return out;
  }

  // A second color of the brand.
  [[nodiscard]] constexpr recipe partner(given_color second) const noexcept {
    recipe out = *this;
    out.second_seed = second;
    out.has_second = true;
    return out;
  }
  // One found from the first.
  [[nodiscard]] constexpr recipe partner(harmony where) const noexcept {
    recipe out = *this;
    out.has_second = false;
    out.turn = where;
    return out;
  }
  // A third color, with the roles that the second has: `third`, `on_third` and so on. It is the
  // other partner of the harmony or, beside a second color that was given, the hue farthest
  // from both. A complement has no other partner: the check refuses it there. The theme is
  // otherwise the same, and one that does not ask has none of those roles.
  [[nodiscard]] constexpr recipe third() const noexcept {
    recipe out = *this;
    out.third_from = third_color::found;
    return out;
  }
  // A third color of the program's own.
  [[nodiscard]] constexpr recipe third(given_color color) const noexcept {
    recipe out = *this;
    out.third_seed = color;
    out.third_from = third_color::given;
    return out;
  }
  // The contrast to aim for and to check.
  [[nodiscard]] constexpr recipe contrast(level aim) const noexcept {
    recipe out = *this;
    out.wanted = aim;
    return out;
  }
  // This color for this role, in both modes or in one. One given for a single mode wins over
  // one given for both; a role given twice for the same mode does not pass.
  [[nodiscard]] constexpr recipe with(role who, given_color color) const noexcept {
    recipe out = *this;
    out.replacements.add({who, color, {true, true}});
    return out;
  }
  [[nodiscard]] constexpr recipe with(mode only, role who, given_color color) const noexcept {
    recipe out = *this;
    out.replacements.add({who, color, {only == mode::light, only == mode::dark}});
    return out;
  }
  // The same for one mode, in the place of what was given for this role in that mode before:
  // for an editor, where a person changes a color again and again.
  [[nodiscard]] constexpr recipe instead(mode only, role who, given_color color) const noexcept {
    recipe out = *this;
    const int now = static_cast<int>(only);
    int kept = 0;
    for (const replacement& each : replacements)
      if (each.who != who || !each.in[now] || each.in[1 - now])
        out.replacements.items[kept++] = each;
    out.replacements.count = kept;
    return out.with(only, who, color);
  }
  // A role of the program's own, or a set of them. In the rule of a set, a role that is a set
  // of the same size gives member i its member i.
  [[nodiscard]] constexpr recipe add(role who, const rule& how) const noexcept {
    recipe out = *this;
    out.additions.add({role_set{who.name, 1}, false, how});
    return out;
  }
  [[nodiscard]] constexpr recipe add(role_set who, const rule& how) const noexcept {
    recipe out = *this;
    out.additions.add({who, true, how});
    return out;
  }
  // Something else that must hold.
  [[nodiscard]] constexpr recipe require(const requirement& what) const noexcept {
    recipe out = *this;
    out.requirements.add(what);
    return out;
  }
  // Leaves one pair unchecked, whichever check names it. A set stands for all its members,
  // and a set with itself for every pair in it.
  [[nodiscard]] constexpr recipe exempt(role first, role second) const noexcept {
    recipe out = *this;
    out.exemptions.add({first, second});
    return out;
  }
  // `checked` (checked.hpp) then refuses a theme with a remark too, in the remark's words: to
  // see them, or to have none that nobody knows of. An exempted pair has none.
  [[nodiscard]] constexpr recipe no_remarks() const noexcept {
    recipe out = *this;
    out.without_remarks = true;
    return out;
  }
  // What fingerprint (derive.hpp) gave when the recipe was saved. Derivation may improve with
  // a version of the library; with this, seeds that give other colors do not pass unnoticed.
  // Overrides, additions and requirements may change freely.
  [[nodiscard]] constexpr recipe expect(std::uint32_t fingerprint) const noexcept {
    recipe out = *this;
    out.expected = fingerprint;
    return out;
  }
};

// The recipe of a theme made from one color.
[[nodiscard]] constexpr recipe from(given_color seed) noexcept {
  recipe out;
  out.seed = seed;
  return out;
}

} // namespace vtr::theme
