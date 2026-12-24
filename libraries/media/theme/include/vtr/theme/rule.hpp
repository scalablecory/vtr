// Rules: how the color of a role comes from the colors before it. A rule is a value, so a
// recipe can hold it, a program can print it and an override can take its place:
//
//   mix(surface, text, 0.1)                               // a tenth of the way to the text
//   like(accent).readable_on({surface}, 4.5)              // that hue, dark enough for text
//   mix(surface, danger, {0.1, 0.2})                      // in a light theme, in a dark one
//   categories({.lightness = 0.75}).clear_of({danger})    // for a set of equal rank
//
// A rule reads the colors as they were rounded and only from roles that come before it. What
// readable_on and apart_from ask is also checked of the color that a role ends up with, so an
// override that breaks it does not pass. `categories` heeds readable_on and clear_of alone.
#pragma once

#include <initializer_list>

#include <vtr/theme/categories.hpp>
#include <vtr/theme/hex.hpp>
#include <vtr/theme/role.hpp>

namespace vtr::theme {

// Dark text on light, or light text on dark.
enum class mode { light, dark };
using enum mode;

// A value for each mode; one alone stands for both.
template <class T>
struct by_mode {
  T in_light{}, in_dark{};

  constexpr by_mode() = default;
  constexpr by_mode(T both) : in_light(both), in_dark(both) {}
  constexpr by_mode(T for_light, T for_dark) : in_light(for_light), in_dark(for_dark) {}

  [[nodiscard]] constexpr const T& operator[](mode which) const noexcept {
    return which == mode::light ? in_light : in_dark;
  }
};

// How much contrast a theme aims for: WCAG 2's level AA (4.5 for text, 3 for the parts of a
// control or a chart) or AAA (7 for text; the parts then get 4.5).
enum class level { standard, high };

// A ratio that rises with the level. A plain number holds at both.
struct ratio {
  double standard = 1, high = 1;

  constexpr ratio(double both) : standard(both), high(both) {}
  constexpr ratio(double normally, double at_high) : standard(normally), high(at_high) {}

  [[nodiscard]] constexpr double at(level wanted) const noexcept {
    return wanted == level::high ? high : standard;
  }
};

// What WCAG asks of text (criteria 1.4.3 and 1.4.6), and of what must be seen without being
// read (1.4.11): an outline, a bar, an icon.
inline constexpr ratio for_text{4.5, 7.0}, for_marks{3.0, 4.5};

// How far a fill is from what it lies on, in Oklab, for a button to be seen as one.
inline constexpr by_mode<double> stands_out{0.13, 0.2};

// At most four roles, for the places that name a few.
struct few_roles {
  static constexpr int most = 4;

  role list[most]{};
  int count = 0;
  bool dropped = false; // more than fit were given: the check of the recipe says so

  constexpr few_roles() = default;
  constexpr few_roles(role one) : list{one}, count(1) {}
  constexpr few_roles(role_set each) : list{each}, count(1) {}
  constexpr few_roles(std::initializer_list<role> given) {
    for (const role& one : given) {
      if (count == most) {
        dropped = true;
        return;
      }
      list[count++] = one;
    }
  }
  [[nodiscard]] constexpr const role* begin() const noexcept { return list; }
  [[nodiscard]] constexpr const role* end() const noexcept { return list + count; }
};

// How to get the color of a role. Made by the functions below; the members are what they
// store, for code that prints or edits a rule.
struct rule {
  // Which of the functions below made it.
  enum class kind { fixed, like, mix, step, ink, categories };

  kind how = kind::fixed;
  by_mode<tone> value{};      // fixed
  role from{}, to{};          // like and ink: `from`; mix and step: both
  by_mode<double> amount{};   // mix: the part of `to`; step: of lightness
  category_options options{}; // categories
  few_roles avoid{};          // hues to keep clear of

  few_roles grounds{};             // what the color must then be readable on
  ratio contrast{1.0};             // with this contrast
  by_mode<double> difference{0.0}; // or at least this far from, in Oklab
  few_roles unlike{};              // and what everyone must tell it from
  double distance = 0;             // by this much

  // Moves the color, as little as it takes, until its contrast on each of these is `least`:
  // darker or lighter, the hue kept.
  [[nodiscard]] constexpr rule readable_on(few_roles on, ratio least = for_text) const noexcept {
    rule out = *this;
    out.grounds = on;
    out.contrast = least;
    return out;
  }
  // The same until it stands out from each of these, for a fill that carries its own text. A
  // fill that is nearly grey moves further, or it would look switched off.
  [[nodiscard]] constexpr rule seen_on(few_roles on,
                                       by_mode<double> least = stands_out) const noexcept {
    rule out = *this;
    out.grounds = on;
    out.difference = least;
    return out;
  }
  // And until everyone can tell it from each of these, with protan, deutan and tritan vision
  // too: `least` as in the requirement apart().
  [[nodiscard]] constexpr rule apart_from(few_roles others, double least) const noexcept {
    rule out = *this;
    out.unlike = others;
    out.distance = least;
    return out;
  }
  // Turns the hue away from those of these colors when it is close to one.
  [[nodiscard]] constexpr rule clear_of(few_roles others) const noexcept {
    rule out = *this;
    out.avoid = others;
    return out;
  }
};

// One color, or one for each mode, whatever the seeds are.
[[nodiscard]] constexpr rule fixed(by_mode<tone> value) noexcept {
  rule out;
  out.value = value;
  return out;
}
[[nodiscard]] constexpr rule fixed(hex value) noexcept { return fixed(tone_of(value)); }
[[nodiscard]] constexpr rule fixed(hex in_light, hex in_dark) noexcept {
  return fixed(by_mode<tone>{tone_of(in_light), tone_of(in_dark)});
}

// The color of another role, usually followed by readable_on.
[[nodiscard]] constexpr rule like(role other) noexcept {
  rule out;
  out.how = rule::kind::like;
  out.from = other;
  return out;
}

// `part` of the way from one role to another, in Oklab: a tint, a divider, a finished bar.
// Mixing towards `text` is darker in a light theme and lighter in a dark one.
[[nodiscard]] constexpr rule mix(role from, role to, by_mode<double> part) noexcept {
  rule out;
  out.how = rule::kind::mix;
  out.from = from;
  out.to = to;
  out.amount = part;
  return out;
}

// `amount` of lightness for a button under the pointer or pressed: darker in a light theme and
// lighter in a dark one, or the other way where the text on it would become hard to read.
[[nodiscard]] constexpr rule step(role fill, role text_on_it, by_mode<double> amount) noexcept {
  rule out;
  out.how = rule::kind::step;
  out.from = fill;
  out.to = text_on_it;
  out.amount = amount;
  return out;
}

// White or nearly black, whichever is readable on the fill.
[[nodiscard]] constexpr rule ink_on(role fill) noexcept {
  rule out;
  out.how = rule::kind::ink;
  out.from = fill;
  return out;
}

// For a role_set: colors of equal rank and one lightness, as different as they can be for
// everyone, the first in the hue of `brand`. readable_on moves the set as one. Give each of
// more than four a label, a place or a shape too.
[[nodiscard]] constexpr rule categories(category_options options = {}) noexcept {
  rule out;
  out.how = rule::kind::categories;
  out.options = options;
  return out;
}
// The same with three lightnesses a little apart: for up to eight where color is the only cue.
[[nodiscard]] constexpr rule distinct(category_options options = {}) noexcept {
  if (options.stagger == 0)
    options.stagger = detail::usual_stagger;
  return categories(options);
}

} // namespace vtr::theme
