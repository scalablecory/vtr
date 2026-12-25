// Rules: how the color of a role comes from the colors before it. A rule is a value, so a
// recipe can hold it, a program can print it and an override can take its place:
//
//   mix(surface, text, 0.1)                               // a tenth of the way to the text
//   like(accent).readable_on({surface}, 4.5)              // that hue, dark enough for text
//   mix(surface, danger, {0.1, 0.2})                      // in a light theme, in a dark one
//   categories({.lightness = 0.75}).clear_of({danger})    // for a set of equal rank
//
// A rule reads the colors as they were rounded and only from roles that come before it.
//
// What a rule promises is also checked of the color that the role ends up with, so an override
// that breaks it does not pass: what readable_on, carries, seen_on, apart_from and clear_of
// ask; that ink_on is readable on its fill, and the text of a `step` on that; that the colors
// of a set can be told apart. `mix`, `fixed` and `like` promise nothing by themselves, and a
// remark asks what such a role is for (check.hpp). In deriving a set, only readable_on,
// carries and clear_of count.
//
// A set that is named in what a rule asks stands for all its members; in the rule of a set of
// the same size, for the member of the same number, unless that is a set of categories.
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

  [[nodiscard]] constexpr const T& operator[](mode which) const& noexcept {
    return which == mode::light ? in_light : in_dark;
  }
  // By value from a temporary, so that `for (hex each : colors.all<lane>()[now])` is safe.
  [[nodiscard]] constexpr T operator[](mode which) && noexcept {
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

// At most eight roles, for the places that name a few.
struct few_roles {
  static constexpr int most = 8;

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

// A list with a limit; one past it is counted as dropped, and the recipe does not pass.
template <class T, int Most>
struct bounded_list {
  static constexpr int most = Most;

  T items[Most]{};
  int count = 0;
  int dropped = 0;

  constexpr void add(const T& item) noexcept {
    if (count == Most)
      ++dropped;
    else
      items[count++] = item;
  }
  [[nodiscard]] constexpr const T* begin() const noexcept { return items; }
  [[nodiscard]] constexpr const T* end() const noexcept { return items + count; }
};

// What a color must be to one other role: made by readable_on, carries, seen_on, apart_from
// and clear_of.
struct need {
  // `readable`: this color on the other; `carried`: the other on this one.
  enum class kind { readable, carried, seen, apart };

  kind what = kind::readable;
  role other{};
  // readable and carried: the contrast, at level::standard and at level::high. seen: the
  // difference in Oklab, in a light and in a dark theme. apart: the first alone, for every
  // vision.
  double least[2]{};

  [[nodiscard]] constexpr bool is_contrast() const noexcept {
    return what == kind::readable || what == kind::carried;
  }
  [[nodiscard]] constexpr double contrast_at(level wanted) const noexcept {
    return least[static_cast<int>(wanted)];
  }
  [[nodiscard]] constexpr double difference_in(mode shown) const noexcept {
    return least[static_cast<int>(shown)];
  }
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
  few_roles avoid{};          // categories: what to keep clear of; fixed: to turn away from
  bounded_list<need, 8> needs{};
  bool settled = false; // `carries` or `decorative` said what the color is for

  // For what lies on something: moves the color, as little as it takes, until its contrast on
  // each of these is `least`, darker or lighter, the hue kept. This and the next four add up,
  // in any number of calls, to eight roles in all.
  [[nodiscard]] constexpr rule readable_on(few_roles on, ratio least = for_text) const noexcept {
    return with_needs(need::kind::readable, on, least.standard, least.high);
  }
  // For what something lies on: moves the color in the same way until each of these texts is
  // readable on it. carries({}) says that no text will be.
  [[nodiscard]] constexpr rule carries(few_roles texts, ratio least = for_text) const noexcept {
    rule out = with_needs(need::kind::carried, texts, least.standard, least.high);
    out.settled = true;
    return out;
  }
  // For a fill that carries its own text: until it stands out from each of these. One that is
  // nearly grey must be farther away, or it would look switched off. One that has to move goes
  // on to a contrast of 3, what WCAG asks of a mark, where it can.
  [[nodiscard]] constexpr rule seen_on(few_roles on,
                                       by_mode<double> least = stands_out) const noexcept {
    return with_needs(need::kind::seen, on, least.in_light, least.in_dark);
  }
  // And until everyone can tell it from each of these, with protan, deutan and tritan vision
  // too: `least` as in the requirement apart().
  [[nodiscard]] constexpr rule apart_from(few_roles others, double least) const noexcept {
    return with_needs(need::kind::apart, others, least, least);
  }
  // A color that nobody takes for one of these: apart_from at 0.05. A set of categories has no
  // hue near theirs either. `distinct` keeps that distance to every vision, `categories` when
  // these are one color, else to normal vision.
  [[nodiscard]] constexpr rule clear_of(few_roles others) const noexcept {
    return how == kind::categories ? turned_from(others) : apart_from(others, detail::kept_clear);
  }
  // For `fixed`: turns the hue a little away from those of these colors when it is close to
  // one. It promises no distance: two reds stay two reds. Beside clear_of, for a color whose
  // hue has a meaning.
  [[nodiscard]] constexpr rule turned_from(few_roles others) const noexcept {
    rule out = *this;
    for (const role& each : others) {
      if (out.avoid.count == few_roles::most)
        out.avoid.dropped = true;
      else
        out.avoid.list[out.avoid.count++] = each;
    }
    out.avoid.dropped = out.avoid.dropped || others.dropped;
    return out;
  }
  // Says that nobody has to read the color or tell it from another: a faded bar, a shade in a
  // pattern.
  [[nodiscard]] constexpr rule decorative() const noexcept {
    rule out = *this;
    out.settled = true;
    return out;
  }

private:
  constexpr rule with_needs(need::kind what, const few_roles& others, double first,
                            double second) const noexcept {
    rule out = *this;
    for (const role& each : others)
      out.needs.add({what, each, {first, second}});
    if (others.dropped)
      ++out.needs.dropped;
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
// everyone, the first in the hue of `brand` or, where the others would then be too alike, in
// one near it. A member has the same hue in the light and the dark theme, since the color is
// often its name. readable_on moves the set as one. Give each of more than four a label, a
// place or a shape too.
[[nodiscard]] constexpr rule categories(category_options options = {}) noexcept {
  rule out;
  out.how = rule::kind::categories;
  out.options = options;
  return out;
}
// The same with up to three lightnesses, a little apart, which helps where color is the only
// cue: one and a half to two times the distance for the color blind. Told to keep clear of
// several colors, it takes lightnesses farther apart. Beyond four, add another cue all the same.
[[nodiscard]] constexpr rule distinct(category_options options = {}) noexcept {
  if (options.stagger == 0)
    options.stagger = -1;
  return categories(options);
}

} // namespace vtr::theme
