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
//
// A theme with colors beyond sRGB (wide.hpp) adds those in oklch(), only those that differ, for
// the screens that say that they have them, and browsers that do not know oklch() keep the hexes:
//
//   @supports(color:oklch(0 0 0)){
//   @media(color-gamut:p3)and (prefers-color-scheme:light){:root{--accent:oklch(...);...}}
//   ...}
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include <vtr/theme/checked.hpp>
#include <vtr/theme/detail/css_writer.hpp>
#include <vtr/theme/palette.hpp>

namespace vtr::theme {

// What a sheet does for screens with more colors than sRGB, when the theme has colors for them.
struct css_options {
  // The colors for Rec. 2020 screens also where a screen has P3 and a high dynamic range: such
  // monitors answer no to the question for Rec. 2020. What a screen or browser cannot show it
  // cuts, which can turn a hue; the contrasts hold after that.
  bool rec2020_on_hdr = false;
  // The rule `wide_pixel`, below.
  bool wide_pixel = false;
};

// Chromium paints a page in sRGB, whatever its style sheet says, unless a picture on it has more
// colors. This is such a picture, of one pixel that nobody sees, for screens with P3. It takes
// the ::after of the root element, which a page then cannot use for something else; it is no
// part of the layout, lets the pointer through, and a screen reader has nothing to read.
//
// Seen to work in one version of one browser on one screen, and no promise of any. It does not
// reach a part of the page that the browser paints as a layer of its own. A content security
// policy that does not allow `data:` for pictures leaves it out, and nothing else breaks. The
// browser may then paint the page in a finer format, which takes more memory.
inline constexpr std::string_view wide_pixel =
    "@media(color-gamut:p3){:root::after{content:\"\";position:absolute;top:0;left:0;width:1px;"
    "height:1px;opacity:.01;pointer-events:none;background:url(data:image/png;base64,"
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAABGNJQ1AMDQABbgPj7wAAAAxJREFUeNpjYGBgAAAABAAB"
    "yOrr+QAAAABJRU5ErkJggg==)}}\n";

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

// The hexes of a checked theme that has more for wider screens, for a caller of
// write_css_properties that writes the rest with write_wide_css_properties, or wants sRGB only.
constexpr const palette& srgb_alone(const palette& colors) noexcept { return colors; }
template <class Color>
constexpr const basic_palette<Color>& srgb_alone(const basic_palette<Color>& colors) noexcept {
  return colors;
}
template <class Colors>
  requires std::same_as<Colors, detail::narrowed_palette>
constexpr std::size_t write_css_properties(std::span<char>, const Colors&,
                                           std::span<const role> = {}) noexcept {
  static_assert(!std::same_as<Colors, detail::narrowed_palette>,
                "this theme has more colors for wider screens: write them with "
                "write_wide_css_properties, and these with srgb_alone(colors)");
  return 0;
}

// What one mode of a theme has for wider screens, for a page with a switch of its own for light
// and dark, to follow what write_css_properties wrote under the same selector:
//
//   write_wide_css_properties(out, colors.in_dark, ":root[data-theme=dark]");
//
//   @supports(color:oklch(0 0 0)){
//   @media(color-gamut:p3){:root[data-theme=dark]{--accent:oklch(...);...}}
//   }
//
// `one` is a mode of a checked or unrounded theme, or a palette of derive_wide. Of a theme of
// sRGB colors it writes nothing. Of the options it reads rec2020_on_hdr; `wide_pixel` is a rule
// for the page to add once.
template <class One>
constexpr std::size_t write_wide_css_properties(std::span<char> out, const One& one,
                                                std::string_view selector,
                                                std::span<const role> only = {},
                                                const css_options& options = {}) noexcept {
  const auto view = detail::view_of(one);
  detail::css_writer to{out};
  if (!detail::has_wider(view, only))
    return 0;
  constexpr bool asks = detail::asks_for_oklch<std::remove_cvref_t<decltype(view.srgb->value[0])>>;
  if (asks)
    to.add(detail::if_oklch);
  for (const gamut on : {gamut::p3, gamut::rec2020})
    detail::write_wider(to, view, on, selector, "", only, options.rec2020_on_hdr);
  if (asks)
    to.add("}\n");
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
template <class Colors>
  requires std::same_as<Colors, detail::narrowed_palette>
constexpr std::size_t write_css(std::span<char>, const Colors&, const Colors&,
                                std::span<const role> = {}) noexcept {
  static_assert(!std::same_as<Colors, detail::narrowed_palette>,
                "this theme has more colors for wider screens: give the whole theme to "
                "write_wide_css, or say srgb_alone(colors) of both modes");
  return 0;
}

// The same for every kind of screen, given a theme of derive_wide, or of checked or unrounded.
// For a theme of sRGB colors it is the sheet above, whatever the options say.
template <class Theme>
constexpr std::size_t write_wide_css(std::span<char> out, const Theme& theme,
                                     std::span<const role> only = {},
                                     const css_options& options = {}) noexcept {
  const auto light = detail::view_of(theme.in_light), dark = detail::view_of(theme.in_dark);
  detail::css_writer to{out};
  to.length = write_css(out, *light.srgb, *dark.srgb, only);
  for (int part = 0; part < detail::wider_parts; ++part)
    detail::write_wider_part(to, light, dark, only, options.rec2020_on_hdr,
                             options.wide_pixel ? wide_pixel : std::string_view{}, part);
  return to.length;
}

namespace detail {
// What is given to css_sheet beside the theme: roles and sets, and at most one css_options.
template <const auto& Each>
inline constexpr bool is_options = std::same_as<std::remove_cvref_t<decltype(Each)>, css_options>;

template <const auto&... Given>
inline constexpr std::size_t roles_among = (std::size_t{!is_options<Given>} + ... + 0);
template <const auto&... Given>
inline constexpr auto only_among = [] {
  static_assert(sizeof...(Given) - roles_among<Given...> <= 1, "a sheet has one css_options");
  std::array<role, roles_among<Given...>> out{};
  [[maybe_unused]] std::size_t at = 0;
  [[maybe_unused]] const auto add = [&](const auto& each) {
    if constexpr (!std::same_as<std::remove_cvref_t<decltype(each)>, css_options>)
      out[at++] = role(each);
  };
  (add(Given), ...);
  return out;
}();
template <const auto&... Given>
inline constexpr css_options options_among = [] {
  css_options out;
  [[maybe_unused]] const auto take = [&](const auto& each) {
    if constexpr (std::same_as<std::remove_cvref_t<decltype(each)>, css_options>)
      out = each;
  };
  (take(Given), ...);
  return out;
}();

// The parts of the sheet for wider screens, each a constant expression of its own: the numbers
// of a theme for Rec. 2020 are too many for one.
template <const auto& Theme, int Part, const auto&... Given>
constexpr void write_wider_part_of(css_writer& to) noexcept {
  constexpr css_options options = options_among<Given...>;
  write_wider_part(to, view_of(Theme.in_light), view_of(Theme.in_dark), only_among<Given...>,
                   options.rec2020_on_hdr, options.wide_pixel ? wide_pixel : std::string_view{},
                   Part);
}
template <const auto& Theme, int Part, const auto&... Given>
inline constexpr auto wider_bytes = [] {
  constexpr std::size_t size = [] {
    css_writer to{{}};
    write_wider_part_of<Theme, Part, Given...>(to);
    return to.length;
  }();
  std::array<char, size> out{};
  css_writer to{out};
  write_wider_part_of<Theme, Part, Given...>(to);
  return out;
}();

template <const auto& Theme, const auto&... Given>
inline constexpr auto css_bytes = [] {
  constexpr const auto& only = only_among<Given...>;
  constexpr css_options options = options_among<Given...>;
  constexpr gamut widest = Theme.in_light.widest;
  static_assert(widest >= gamut::p3 || !options.wide_pixel,
                "wide_pixel is for a theme with colors beyond sRGB, and this one has none");
  static_assert(widest >= gamut::rec2020 || !options.rec2020_on_hdr,
                "rec2020_on_hdr is for a theme with colors beyond P3, and this one has none");
  constexpr const auto& light = *view_of(Theme.in_light).srgb;
  constexpr const auto& dark = *view_of(Theme.in_dark).srgb;
  for (const role& each : only)
    if (light.all(each).empty())
      the_theme_has_no_such_role_add_it_to_the_recipe();
  constexpr std::size_t plain = write_css({}, light, dark, only);
  if constexpr (widest == gamut::srgb) {
    std::array<char, plain> out{};
    write_css(out, light, dark, only);
    return out;
  } else {
    return [&]<int... Part>(std::integer_sequence<int, Part...>) {
      std::array<char, plain + (wider_bytes<Theme, Part, Given...>.size() + ...)> out{};
      css_writer to{out, write_css(out, light, dark, only)};
      (to.add(
           {wider_bytes<Theme, Part, Given...>.data(), wider_bytes<Theme, Part, Given...>.size()}),
       ...);
      return out;
    }(std::make_integer_sequence<int, wider_parts>{});
  }
}();
} // namespace detail

// The sheet of a checked theme with both modes, written by the compiler, for every kind of
// screen that the theme has colors for. `Only` are the roles and sets to keep, each a constexpr
// variable: css_sheet<colors, accent, on_accent, lane>. One that the theme does not have does
// not compile. A css_options may be among them.
template <const auto& Theme, const auto&... Only>
inline constexpr std::string_view css_sheet{detail::css_bytes<Theme, Only...>.data(),
                                            detail::css_bytes<Theme, Only...>.size()};

} // namespace vtr::theme
