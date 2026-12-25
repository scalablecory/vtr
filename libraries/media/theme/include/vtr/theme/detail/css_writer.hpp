// How css.hpp writes a sheet: its properties, and the blocks for wider screens.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

#include <vtr/theme/derive.hpp>
#include <vtr/theme/finding.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/shade.hpp>

namespace vtr::theme::detail {

// Counts what it is given and keeps what fits.
struct css_writer {
  std::span<char> out;
  std::size_t length = 0;

  constexpr css_writer& add(std::string_view words) noexcept {
    for (const char c : words) {
      if (length < out.size())
        out[length] = c;
      ++length;
    }
    return *this;
  }
};

constexpr bool named(const role& who, std::span<const role> only) noexcept {
  for (const role& each : only)
    if (each.name == who.name && (each.member == role::single || each.member == who.member))
      return true;
  return only.empty();
}

template <class Color>
constexpr void write_property(css_writer& to, const role& who, const Color& value) noexcept {
  to.add("--");
  to.add(who.name);
  if (who.member >= 0)
    to.add(bounded_text<16>().add("-").add_number(static_cast<std::uint64_t>(who.member)).view());
  to.add(":");
  to.add(value.css());
  to.add(";");
}
template <class Color>
constexpr void write_properties(css_writer& to, const basic_palette<Color>& colors,
                                std::span<const role> only) noexcept {
  for (int i = 0; i < colors.count; ++i)
    if (named(colors.who[i], only))
      write_property(to, colors.who[i], colors.value[i]);
}

// One mode of a theme, wherever its parts are; null for a gamut that it has none for.
template <class Plain>
struct wide_view {
  const basic_palette<Plain>* srgb = nullptr;
  const basic_palette<p3_shade>* p3 = nullptr;
  const basic_palette<rec2020_shade>* rec2020 = nullptr;
};
template <class Plain>
constexpr wide_view<Plain> view_of(const basic_wide_palette<Plain>& of) noexcept {
  return {&of.srgb, of.widest >= gamut::p3 ? &of.p3 : nullptr,
          of.widest >= gamut::rec2020 ? &of.rec2020 : nullptr};
}
// Of checked<look, dark> or unrounded<look, dark>.
template <class One>
  requires requires { One::widest; }
constexpr auto view_of(const One&) noexcept {
  wide_view<std::remove_cvref_t<decltype(One::colors.value[0])>> out;
  out.srgb = &One::colors;
  if constexpr (One::widest >= gamut::p3)
    out.p3 = &One::template on<color::display_p3>::passed();
  if constexpr (One::widest >= gamut::rec2020)
    out.rec2020 = &One::template on<color::rec2020>::passed();
  return out;
}

// Whether the wider theme has another color for a role: the rest of a sheet has it already.
template <class Color, class Narrower>
constexpr bool differs(const basic_palette<Color>& colors, const basic_palette<Narrower>& before,
                       int at) noexcept {
  return colors.value[at] != Color(before.value[at]);
}
template <class Color, class Narrower>
constexpr bool any_differs(const basic_palette<Color>& colors,
                           const basic_palette<Narrower>& before,
                           std::span<const role> only) noexcept {
  for (int i = 0; i < colors.count; ++i)
    if (named(colors.who[i], only) && differs(colors, before, i))
      return true;
  return false;
}

// The properties of a wider theme that are not those of the one before it, for the screens that
// `query` names, or nothing.
template <class Color, class Narrower>
constexpr void write_block(css_writer& to, std::string_view query, std::string_view selector,
                           const basic_palette<Color>& colors,
                           const basic_palette<Narrower>& before,
                           std::span<const role> only) noexcept {
  if (!any_differs(colors, before, only))
    return;
  to.add("@media").add(query).add("{").add(selector).add("{");
  for (int i = 0; i < colors.count; ++i)
    if (named(colors.who[i], only) && differs(colors, before, i))
      write_property(to, colors.who[i], colors.value[i]);
  to.add("}}\n");
}

// What a mode has for the screens of one gamut. `mode_query` is
// "and (prefers-color-scheme:dark)", or nothing where the selector says which mode it is.
template <class Plain>
constexpr void write_wider(css_writer& to, const wide_view<Plain>& of, gamut on,
                           std::string_view selector, std::string_view mode_query,
                           std::span<const role> only, bool rec2020_on_hdr) noexcept {
  bounded_text<256> query;
  if (on == gamut::p3 && of.p3 != nullptr)
    write_block(to, query.add("(color-gamut:p3)").add(mode_query), selector, *of.p3, *of.srgb,
                only);
  if (on == gamut::rec2020 && of.rec2020 != nullptr) {
    query.add("(color-gamut:rec2020)").add(mode_query);
    if (rec2020_on_hdr)
      query.add(",(color-gamut:p3)and (dynamic-range:high)").add(mode_query);
    write_block(to, query, selector, *of.rec2020, *of.p3, only);
  }
}

template <class Plain>
constexpr bool has_wider(const wide_view<Plain>& of, std::span<const role> only) noexcept {
  return (of.p3 != nullptr && any_differs(*of.p3, *of.srgb, only)) ||
         (of.rec2020 != nullptr && any_differs(*of.rec2020, *of.p3, only));
}

// The wider blocks behind the question whether a browser reads oklch(), which a sheet that is
// written in it all through does not ask.
inline constexpr std::string_view if_oklch = "@supports(color:oklch(0 0 0)){\n";
template <class Plain>
inline constexpr bool asks_for_oklch = !requires { typename Plain::space; };

// What a whole sheet has after the colors of sRGB, a part at a time: the question, a block for
// each mode and gamut, and the end with `last`, a rule or nothing.
inline constexpr int wider_parts = 6;
template <class Plain>
constexpr void write_wider_part(css_writer& to, const wide_view<Plain>& light,
                                const wide_view<Plain>& dark, std::span<const role> only,
                                bool rec2020_on_hdr, std::string_view last, int part) noexcept {
  if (part > 0 && part < wider_parts - 1) {
    write_wider(to, part <= 2 ? light : dark, part % 2 == 1 ? gamut::p3 : gamut::rec2020, ":root",
                part <= 2 ? "and (prefers-color-scheme:light)" : "and (prefers-color-scheme:dark)",
                only, rec2020_on_hdr);
    return;
  }
  if (!has_wider(light, only) && !has_wider(dark, only))
    return;
  if (asks_for_oklch<Plain>)
    to.add(part == 0 ? if_oklch : "}\n");
  if (part != 0)
    to.add(last);
}

} // namespace vtr::theme::detail
