// A sheet for screens with more colors than sRGB (css.hpp): which blocks it has and for whom,
// that only what differs is written, its options, and pages with a switch of their own.
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/css.hpp>
#include <vtr/theme/unrounded.hpp>
#include <vtr/theme/wide.hpp>

namespace theme = vtr::theme;
namespace color = vtr::color;
using namespace theme::roles;
using theme::dark, theme::light;

namespace {
constexpr auto look = theme::from(theme::p3(0x00c26e));
constexpr theme::checked<look> colors;
constexpr theme::unrounded<look> exact;
constexpr auto loud = theme::from(theme::oklch(0.70165, 0.31871, 158.12));
constexpr theme::checked<loud> loud_colors;
constexpr auto quiet = theme::from(0x6d28d9);
constexpr theme::checked<quiet> plain;

constexpr theme::css_options pixel{.wide_pixel = true};
constexpr theme::css_options both{.rec2020_on_hdr = true, .wide_pixel = true};

// What `write` gives in a heap buffer of exactly `size`.
template <class Write>
std::string in_room(std::size_t size, Write write) {
  const std::unique_ptr<char[]> room(new char[size]);
  const std::size_t length = write(std::span<char>(room.get(), size));
  return {room.get(), length < size ? length : size};
}
template <class Write>
std::string whole(Write write) {
  return in_room(write(std::span<char>{}), write);
}
std::size_t times(std::string_view in, std::string_view what) {
  std::size_t count = 0;
  for (std::size_t at = in.find(what); at != std::string_view::npos; at = in.find(what, at + 1))
    ++count;
  return count;
}
} // namespace

TEST_CASE(
    "a sheet has the hexes for all, and what a P3 screen sees otherwise behind its question") {
  constexpr std::string_view sheet = theme::css_sheet<colors, ground, accent>;
  CHECK_EQ(sheet, ":root{color-scheme:light dark;--ground:#f3f7f4;--accent:#00c06f;}\n"
                  "@media(prefers-color-scheme:dark){:root{--ground:#0a100c;--accent:#00c06f;}}\n"
                  "@supports(color:oklch(0 0 0)){\n"
                  "@media(color-gamut:p3)and (prefers-color-scheme:light){:root{"
                  "--accent:oklch(0.70165 0.22602 158.12);}}\n"
                  "@media(color-gamut:p3)and (prefers-color-scheme:dark){:root{"
                  "--accent:oklch(0.70165 0.22602 158.12);}}\n"
                  "}\n");
}

TEST_CASE("each color that differs is in its block once, and no other") {
  constexpr std::string_view sheet = theme::css_sheet<colors>;
  const std::size_t at = sheet.find("@supports");
  REQUIRE(at != std::string_view::npos);
  const std::string_view wide = sheet.substr(at);
  const std::size_t half = wide.find("scheme:dark)");
  const auto& before = colors.in_light.colors;
  const auto& after = theme::on<color::display_p3, colors>.in_light.colors;
  int differ = 0;
  for (int i = 0; i < before.count; ++i) {
    const bool changed = after.value[i] != theme::p3_shade(before.value[i]);
    differ += changed;
    CHECK_EQ(times(wide.substr(0, half), "--" + std::string(before.who[i].name) + ":" +
                                             std::string(after.value[i].css().view()) + ";"),
             changed ? 1u : 0u);
  }
  CHECK(differ > 5 && differ < before.count / 2);
}

TEST_CASE("a theme beyond P3 has a block for each, the wider one later") {
  constexpr std::string_view sheet = theme::css_sheet<loud_colors, accent>;
  CHECK_EQ(sheet.substr(sheet.find("@supports")),
           "@supports(color:oklch(0 0 0)){\n"
           "@media(color-gamut:p3)and (prefers-color-scheme:light){:root{"
           "--accent:oklch(0.70945 0.23829 155.944);}}\n"
           "@media(color-gamut:rec2020)and (prefers-color-scheme:light){:root{"
           "--accent:oklch(0.70165 0.31871 158.12);}}\n"
           "@media(color-gamut:p3)and (prefers-color-scheme:dark){:root{"
           "--accent:oklch(0.70945 0.23829 155.944);}}\n"
           "@media(color-gamut:rec2020)and (prefers-color-scheme:dark){:root{"
           "--accent:oklch(0.70165 0.31871 158.12);}}\n"
           "}\n");
}

TEST_CASE("the colors for Rec. 2020 go to HDR screens with P3 when asked") {
  constexpr std::string_view sheet = theme::css_sheet<loud_colors, accent, both>;
  CHECK_EQ(times(sheet, "@media(color-gamut:rec2020)and (prefers-color-scheme:dark),"
                        "(color-gamut:p3)and (dynamic-range:high)and (prefers-color-scheme:dark){"),
           1u);
  CHECK_EQ(times(sheet, "(dynamic-range:high)and (prefers-color-scheme:light){"), 1u);
  CHECK_EQ(times(theme::css_sheet<loud_colors, accent>, "dynamic-range"), 0u);
}

TEST_CASE("the wide pixel is there once when asked, and is the whole of the difference") {
  constexpr std::string_view with = theme::css_sheet<colors, pixel>;
  constexpr std::string_view without = theme::css_sheet<colors>;
  CHECK_EQ(with, std::string(without) + std::string(theme::wide_pixel));
  CHECK(theme::wide_pixel.starts_with("@media(color-gamut:p3){:root::after{content:\"\";"));
  CHECK(theme::wide_pixel.find("pointer-events:none") != std::string_view::npos);
  CHECK(theme::wide_pixel.ends_with(")}}\n"));
}

TEST_CASE("an unrounded sheet asks only for the screen") {
  constexpr std::string_view sheet = theme::css_sheet<exact>;
  CHECK_EQ(times(sheet, "@supports"), 0u);
  CHECK_EQ(times(sheet, "#"), 0u);
  CHECK_EQ(times(sheet, "@media(color-gamut:p3)and (prefers-color-scheme:"), 2u);
  CHECK_EQ(times(sheet, "--ground:"), 2u);
}

TEST_CASE("the running program writes the sheet for all screens that the compiler wrote") {
  const auto of = theme::derive_wide(look);
  CHECK(whole([&](std::span<char> out) { return theme::write_wide_css(out, of); }) ==
        theme::css_sheet<colors>);
  CHECK(whole([&](std::span<char> out) { return theme::write_wide_css(out, of, {}, pixel); }) ==
        theme::css_sheet<colors, pixel>);
  const auto fine = theme::derive_wide_unrounded(look);
  CHECK(whole([&](std::span<char> out) { return theme::write_wide_css(out, fine); }) ==
        theme::css_sheet<exact>);
  const std::string_view known = theme::css_sheet<colors, pixel>;
  for (const std::size_t size : {std::size_t{0}, std::size_t{2600}, known.size() - 1}) {
    std::size_t length = 0;
    const auto written = in_room(size, [&](std::span<char> out) {
      return length = theme::write_wide_css(out, of, {}, pixel);
    });
    CHECK_EQ(length, known.size());
    CHECK(written == known.substr(0, size));
  }
}

TEST_CASE("a theme of sRGB colors has the plain sheet and nothing for wider screens") {
  const auto of = theme::derive_wide(quiet);
  CHECK(whole([&](std::span<char> out) { return theme::write_wide_css(out, of, {}, both); }) ==
        theme::css_sheet<plain>);
  CHECK_EQ(theme::write_wide_css_properties({}, plain.in_dark, ":root"), std::size_t{0});
  CHECK_EQ(theme::write_wide_css_properties({}, of.in_dark, ":root"), std::size_t{0});
}

TEST_CASE("a choice of roles that are the same everywhere brings no wider block and no pixel") {
  CHECK_EQ(times(theme::css_sheet<colors, ground, text, pixel>, "color-gamut"), 0u);
}

TEST_CASE("a page with a switch of its own has each mode under its selector") {
  const theme::role only[] = {accent, ground};
  const std::string_view selector = ":root[data-theme=dark]";
  const std::string expected = "@supports(color:oklch(0 0 0)){\n"
                               "@media(color-gamut:p3){:root[data-theme=dark]{"
                               "--accent:oklch(0.70165 0.22602 158.12);}}\n"
                               "}\n";
  CHECK_EQ(whole([&](std::span<char> out) {
             return theme::write_wide_css_properties(out, colors.in_dark, selector, only);
           }),
           expected);
  const auto of = theme::derive_wide(look, dark);
  CHECK_EQ(whole([&](std::span<char> out) {
             return theme::write_wide_css_properties(out, of, selector, only);
           }),
           expected);
  // The hexes that go before it, by a caller that says it knows.
  CHECK_EQ(whole([&](std::span<char> out) {
             return theme::write_css_properties(out, theme::srgb_alone(colors.in_dark.colors),
                                                only);
           }),
           "--ground:#0a100c;--accent:#00c06f;");
  constexpr theme::css_options hdr{.rec2020_on_hdr = true};
  const auto beyond = theme::derive_wide(loud, dark);
  CHECK_EQ(times(whole([&](std::span<char> out) {
                   return theme::write_wide_css_properties(out, beyond, selector, only, hdr);
                 }),
                 "@media(color-gamut:rec2020),(color-gamut:p3)and (dynamic-range:high){"),
           1u);
}
