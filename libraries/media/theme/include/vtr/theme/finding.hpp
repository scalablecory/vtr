// What is wrong with a theme, as values, and as a line for a person to read:
//
//   text-soft #8a8f98 on raised #ffffff: contrast 3.24, needs 4.5; #6f747c has it
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vtr/charconv/hex.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/theme/hex.hpp>
#include <vtr/theme/role.hpp>

namespace vtr::theme {

namespace detail {
// finding::kind, one type whatever the colors.
struct finding_kinds {
  // What a finding is about, and which of its members say more.
  enum class kind {
    // From check, for which a theme does not compile:
    contrast,     // `first` on `second`: `got` is below `needed`
    apart,        // `first` and `second` look alike to `who`: `got` is below `needed`
    crowded,      // `first` and `second` of a set that has too little room are one color
    unseen,       // `first` lies on `second` and nearly has its color: `got` is below `needed`
    order,        // `second` breaks the run of lightness after `first`
    outside,      // `first` was given a color no gamut here has; `suggestion` is the nearest
    unknown_role, // `first` is named by an override, a rule or a requirement and is no role
    given_twice,  // `first` has two overrides for one mode, or is added under a name in use
    bad_name,     // the name of `first` has more than lower-case letters, digits and '-'
    too_long,     // the rule of `first`, or the recipe (then no role), has more than fits
    changed,      // the seeds give other colors than when the recipe was saved
    no_third,     // the recipe asks for a third color, `first`, of a harmony that has none
    // From remarks, which never stop a theme:
    close,     // the fills `first` and `second` are nearly one color
    faint,     // `first` is not `second`, the color given, which would not stand out
    wordless,  // the same, because no text would be readable on it
    alike,     // `first`, of a set, and `second`, of it or avoided by it, look alike to `who`;
               // or a fill and `danger`, or `third` and another fill
    blends,    // the fill `first` has a contrast on `second`, `got`, below that of a mark
    meaning,   // `first`, of a set, is close to the status `second`, which has a meaning
    unchecked, // nothing says what `first`, a role of the recipe, is for
    bare,      // the same, though other colors lie on it: which text does?
    still,     // the step `first` has nearly the color of its fill, `second`
  };
};
} // namespace detail

// One thing wrong with a theme, or worth knowing about it.
template <class Color>
struct basic_finding {
  using kind = detail::finding_kinds::kind;

  kind what = kind::contrast;
  role first{}, second{};
  Color first_color{}, second_color{};
  double got = 0, needed = 0;
  vision who = vision::normal;
  bool has_suggestion = false;
  Color suggestion{};            // the nearest shade of `first` that satisfies this one check
  bool for_second = false;       // or of `second`, the one of the two that the program gave
  std::uint32_t fingerprint = 0; // changed: the one the seeds have now
};

using finding = basic_finding<hex>;

// The findings of one theme.
template <class Color>
struct basic_report {
  static constexpr int most = 48;
  using finding = basic_finding<Color>;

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
using report = basic_report<hex>;

// Text of a bounded length, held by value. What does not fit is cut off.
template <std::size_t Most>
struct bounded_text {
  char text[Most]{};
  std::size_t length = 0;

  [[nodiscard]] constexpr const char* data() const noexcept { return text; }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return length; }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {text, length}; }
  constexpr operator std::string_view() const noexcept { return view(); }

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
  // "0x1f78b5", as C++ writes it; at least `digits` digits.
  constexpr bounded_text& add_code(std::uint32_t code, std::size_t digits = 6) noexcept {
    char buffer[8]{};
    return add("0x").add({buffer, charconv::format_hex(code, buffer, digits)});
  }
};

namespace detail {
using line = bounded_text<240>;

template <class Color>
constexpr line& name(line& out, const role& who, const Color& value) noexcept {
  return out.add_role(who).add(" ").add(value.css());
}
// As C++ gives the color to a recipe.
constexpr line& add_given(line& out, hex value) noexcept { return out.add_code(value.code); }

constexpr bool is_of_third(const role& who) noexcept {
  for (const role& each : {roles::other_partner, roles::third, roles::on_third, roles::third_hover,
                           roles::third_active, roles::third_text, roles::third_tint})
    if (who == each)
      return true;
  return false;
}

constexpr std::string_view to_vision(vision who) noexcept {
  switch (who) {
  case vision::protan:
    return " to protan vision";
  case vision::deutan:
    return " to deutan vision";
  case vision::tritan:
    return " to tritan vision";
  case vision::normal:
    break;
  }
  return "";
}

// The words for a remark.
template <class Color>
constexpr void describe_remark(line& out, const basic_finding<Color>& found) noexcept {
  using finding = basic_finding<Color>;
  if (found.what == finding::kind::close) {
    name(out, found.first, found.first_color).add(" is close to ");
    name(out, found.second, found.second_color);
    out.add("; where both are buttons, give one of them an outline or an icon");
    return;
  }
  if (found.what == finding::kind::alike) {
    name(out, found.first, found.first_color).add(" and ");
    name(out, found.second, found.second_color).add(" look alike").add(to_vision(found.who));
    out.add(": ").add_decimal(found.got, 3).add(" apart, ").add_decimal(found.needed, 3);
    out.add(found.first.name == found.second.name
                ? " is better; fewer colors, distinct() or a label helps"
                : " is better; a label or a shape helps");
    return;
  }
  if (found.what == finding::kind::blends) {
    name(out, found.first, found.first_color).add(" on ");
    name(out, found.second, found.second_color).add(" has contrast ").add_decimal(found.got);
    out.add(", and a mark needs ").add_decimal(found.needed, 1).add("; give it an outline");
    return;
  }
  if (found.what == finding::kind::meaning) {
    name(out, found.first, found.first_color).add(" is close to ");
    name(out, found.second, found.second_color).add(", which means something; .clear_of(");
    out.add_role(found.second).add(") keeps the set away");
    return;
  }
  if (found.what == finding::kind::unchecked) {
    out.add("nothing says what ").add_role(found.first).add(" is for: .carries({text}) for a ");
    out.add("background, .readable_on(...) for what lies on one, .decorative() for neither");
    return;
  }
  if (found.what == finding::kind::bare) {
    out.add("other colors lie on ").add_role(found.first).add(", and nothing says which text ");
    out.add("does: .carries({text}), or .carries({}) for none");
    return;
  }
  if (found.what == finding::kind::still) {
    name(out, found.first, found.first_color).add(" looks like ");
    name(out, found.second, found.second_color).add(", so nobody sees the change; .with(");
    out.add_role(found.first).add(", ...) or an outline shows it");
    return;
  }
  name(out, found.first, found.first_color).add(", not ").add(found.second_color.css());
  out.add(found.what == finding::kind::faint ? ", which would not stand out from the surfaces"
                                             : ", on which no text would be readable");
  out.add("; .with(").add_role(found.first).add(", ");
  add_given(out, found.second_color).add(") insists");
}
} // namespace detail

// One finding in a line: both roles, their colors and the numbers.
template <class Color>
[[nodiscard]] constexpr bounded_text<240> describe(const basic_finding<Color>& found) noexcept {
  using kind = detail::finding_kinds::kind;
  detail::line out;
  switch (found.what) {
  case kind::contrast:
    detail::name(out, found.first, found.first_color).add(" on ");
    detail::name(out, found.second, found.second_color).add(": contrast ");
    out.add_decimal(found.got);
    // Of a wide color: the contrast is there until a screen cuts what it does not have.
    if constexpr (requires { detail::light_of(found.first_color).on; })
      if (detail::contrast_of(detail::light_of(found.first_color).on[0],
                              detail::light_of(found.second_color).on[0]) >= found.needed)
        out.add(" on a screen with fewer colors");
    out.add(", needs ").add_decimal(found.needed, 1);
    if (!found.has_suggestion)
      break;
    out.add("; ");
    if (found.for_second)
      out.add_role(found.second).add(" ");
    out.add(found.suggestion.css()).add(" has it");
    break;
  case kind::apart:
    detail::name(out, found.first, found.first_color).add(" and ");
    detail::name(out, found.second, found.second_color).add(" look alike");
    out.add(detail::to_vision(found.who)).add(": ");
    out.add_decimal(found.got, 3).add(" apart, needs ").add_decimal(found.needed, 3);
    out.add("; change one, or .exempt(").add_role(found.first).add(", ");
    out.add_role(found.second).add(")");
    break;
  case kind::crowded:
    detail::name(out, found.first, found.first_color).add(" and ");
    detail::name(out, found.second, found.second_color).add(" are one color: ");
    out.add("there is no room for so many; ask for fewer, name fewer in clear_of, or ask for ");
    out.add("less contrast");
    break;
  case kind::unseen:
    detail::name(out, found.first, found.first_color).add(" is lost on ");
    detail::name(out, found.second, found.second_color).add(": ");
    out.add_decimal(found.got, 3).add(" apart, needs ").add_decimal(found.needed, 3);
    break;
  case kind::order:
    detail::name(out, found.second, found.second_color);
    out.add(" breaks the order of lightness after ");
    detail::name(out, found.first, found.first_color);
    out.add("; change one, or .exempt(").add_role(found.first).add(", ");
    out.add_role(found.second).add(")");
    break;
  case kind::outside:
    out.add_role(found.first).add(": no screen has this color, not even one of Rec. 2020; ");
    out.add("the nearest here is ").add(found.suggestion.css());
    break;
  case kind::no_third:
    out.add(
        "a complement is one color, so there is no third to find: .third(0x...) gives one, and ");
    out.add(".partner(theme::harmony::triad) or another harmony has one");
    break;
  case kind::unknown_role:
    out.add("no role \"").add_role(found.first).add("\" at the place where it is named; ");
    if (detail::is_of_third(found.first)) {
      out.add(".third() gives the theme a third color with its roles");
      break;
    }
    out.add("add it ");
    out.add("before that: .add(").add_role(found.first).add(", ...)");
    break;
  case kind::given_twice:
    out.add_role(found.first).add(" is given twice");
    break;
  case kind::bad_name:
    out.add("the role name \"").add_role(found.first);
    out.add("\" may have only lower-case letters, digits and '-', and starts with a letter");
    break;
  case kind::too_long:
    if (found.first.name.empty())
      out.add("too much for one recipe: 32 roles or sets, 96 overrides, 32 requirements, 32 "
              "exemptions and 192 colors at most");
    else
      out.add_role(found.first)
          .add(": a list names at most 8 roles, and a rule asks something of 8 at most");
    break;
  case kind::changed:
    out.add("these seeds now give other colors than when the recipe was saved; to accept "
            "them, .expect(")
        .add_code(found.fingerprint, 8)
        .add(")");
    break;
  case kind::close:
  case kind::faint:
  case kind::wordless:
  case kind::alike:
  case kind::blends:
  case kind::meaning:
  case kind::unchecked:
  case kind::bare:
  case kind::still:
    detail::describe_remark(out, found);
    break;
  }
  return out;
}

} // namespace vtr::theme
