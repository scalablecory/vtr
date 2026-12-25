// For the programs that snippet_shard.py writes: the colors that a compiler gave a snippet are
// the ones that the studio shows for its link, role for role and bit for bit.
#pragma once

#include <string_view>
#include <type_traits>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/wide.hpp>

#include "../studio/link.hpp"

template <class Color>
void check_palette(const vtr::theme::basic_palette<Color>& compiled,
                   const vtr::theme::basic_palette<Color>& page) {
  CHECK(compiled.count > 30);
  CHECK_EQ(compiled.count, page.count);
  int others = 0;
  for (int i = 0; i < compiled.count; ++i)
    others += compiled.who[i] != page.who[i] || !(compiled.value[i] == page.value[i]);
  CHECK_EQ(others, 0);
}

// For every kind of screen that the theme is for. `Colors` is the snippet's checked<look>, and
// `Widest` is look.widest().
template <class Colors, vtr::theme::gamut Widest>
void check_colors(std::string_view link) {
  namespace theme = vtr::theme;
  using light = std::remove_cvref_t<decltype(Colors::in_light)>;
  using dark = std::remove_cvref_t<decltype(Colors::in_dark)>;
  const auto read = studio::read_link(link);
  REQUIRE(read.has_value());
  const auto shown = theme::derive_wide(read->what.built());
  check_palette(light::colors, shown[theme::light].srgb);
  check_palette(dark::colors, shown[theme::dark].srgb);
  CHECK(shown[theme::light].widest == Widest);
  if constexpr (Widest >= theme::gamut::p3) {
    check_palette(light::template on<vtr::color::display_p3>::passed(), shown[theme::light].p3);
    check_palette(dark::template on<vtr::color::display_p3>::passed(), shown[theme::dark].p3);
  }
  if constexpr (Widest >= theme::gamut::rec2020) {
    check_palette(light::template on<vtr::color::rec2020>::passed(), shown[theme::light].rec2020);
    check_palette(dark::template on<vtr::color::rec2020>::passed(), shown[theme::dark].rec2020);
  }
}
