// A theme as a style sheet of custom properties, light and dark in one:
//
//   constexpr std::string_view sheet = theme::css_sheet<colors>;   // in the binary
//
//   :root{color-scheme:light dark;--ground:#f6f5fa;--lane-0:#8470c5;...}
//   @media(prefers-color-scheme:dark){:root{--ground:#0c0b12;...}}
//
//   button { background: var(--accent); color: var(--on-accent); }
//
// A role's property is its name, and a member of a set adds its number, from 0. For a page that
// uses few of the roles, name them, and only those are written.
//
// The colors are the 24 bits that the program has too. For a sheet with the colors before that
// rounding, in oklch(), give the same functions the theme that unrounded.hpp makes.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include <vtr/theme/checked.hpp>
#include <vtr/theme/finding.hpp>
#include <vtr/theme/palette.hpp>

namespace vtr::theme {

namespace detail {
// Counts what it is given and keeps what fits.
struct css_writer {
  std::span<char> out;
  std::size_t length = 0;

  constexpr void add(std::string_view words) noexcept {
    for (const char c : words) {
      if (length < out.size())
        out[length] = c;
      ++length;
    }
  }
};

constexpr bool named(const role& who, std::span<const role> only) noexcept {
  for (const role& each : only)
    if (each.name == who.name && (each.member == role::single || each.member == who.member))
      return true;
  return only.empty();
}

template <class Color>
constexpr void write_properties(css_writer& to, const basic_palette<Color>& colors,
                                std::span<const role> only) noexcept {
  for (int i = 0; i < colors.count; ++i) {
    if (!named(colors.who[i], only))
      continue;
    to.add("--");
    to.add(colors.who[i].name);
    if (colors.who[i].member >= 0)
      to.add(bounded_text<16>()
                 .add("-")
                 .add_number(static_cast<std::uint64_t>(colors.who[i].member))
                 .view());
    to.add(":");
    to.add(colors.value[i].css().view());
    to.add(";");
  }
}
} // namespace detail

// "--ground:#f6f5fa;--surface:#fbfbfd;" and so on, without a selector: for a `style`
// attribute, or a rule of the program's own (:root[data-theme=dark]). `only` leaves out what
// it does not name; a set's name stands for all its members, and a name that the theme does not
// have for nothing. Returns the length of the whole
// text; when that is more than out.size(), `out` holds the beginning.
//
// Names are written as they are, so take them from a theme that check has passed.
template <class Color>
constexpr std::size_t write_css_properties(std::span<char> out, const basic_palette<Color>& colors,
                                           std::span<const role> only = {}) noexcept {
  detail::css_writer to{out};
  detail::write_properties(to, colors, only);
  return to.length;
}

// The whole sheet: the light theme, and the dark one where the reader prefers it. The same
// rules as for write_css_properties.
template <class Color>
constexpr std::size_t write_css(std::span<char> out, const basic_palette<Color>& light,
                                const basic_palette<Color>& dark,
                                std::span<const role> only = {}) noexcept {
  detail::css_writer to{out};
  to.add(":root{color-scheme:light dark;");
  detail::write_properties(to, light, only);
  to.add("}\n@media(prefers-color-scheme:dark){:root{");
  detail::write_properties(to, dark, only);
  to.add("}}\n");
  return to.length;
}

namespace detail {
template <const auto& Theme, const auto&... Only>
inline constexpr auto css_bytes = [] {
  constexpr std::array<role, sizeof...(Only)> only{role(Only)...};
  constexpr const auto &light = Theme.in_light.colors, &dark = Theme.in_dark.colors;
  for (const role& each : only)
    if (light.all(each).empty())
      the_theme_has_no_such_role_add_it_to_the_recipe();
  constexpr std::size_t size = write_css({}, light, dark, only);
  std::array<char, size> out{};
  write_css(out, light, dark, only);
  return out;
}();
} // namespace detail

// The sheet of a checked theme with both modes, written by the compiler. `Only` are the roles
// and sets to keep, each a constexpr variable: css_sheet<colors, accent, on_accent, lane>. One
// that the theme does not have does not compile.
template <const auto& Theme, const auto&... Only>
inline constexpr std::string_view css_sheet{detail::css_bytes<Theme, Only...>.data(),
                                            detail::css_bytes<Theme, Only...>.size()};

} // namespace vtr::theme
