// A theme before it is rounded to 24 bits (unrounded.hpp, shade.hpp): that it is the same theme,
// that what it must hold holds for the decimals as they are written, and the sheet in oklch().
#include <cstdint>
#include <string>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/check.hpp>
#include <vtr/theme/unrounded.hpp>

namespace theme = vtr::theme;
namespace color = vtr::color;
using namespace theme::roles;
using theme::dark, theme::hex, theme::light, theme::shade;

namespace {
constexpr theme::role track{"track"};
constexpr theme::role_set lane{"lane", 4};
constexpr auto look = theme::from(0x6d28d9)
                          .with(light, danger, 0xb00020)
                          .add(track, theme::mix(surface, text, 0.08).carries(text_soft))
                          .add(lane, theme::categories().clear_of(danger));
constexpr theme::checked<look> plain;
constexpr theme::unrounded<look> exact;
constexpr theme::unrounded<look, dark> night;

// Recipes of each kind, by turns. The last two seeds have a text whose contrast the decimals of
// its hex miss by the last digit.
theme::recipe recipe_of(int which) {
  constexpr std::uint32_t seeds[] = {0x6d28d9, 0xffb300, 0x0f766e, 0x262799, 0xe11d48, 0x808080,
                                     0x000000, 0xffffff, 0x00ff00, 0x3b82f6, 0x8a4893, 0x1d06fd};
  theme::recipe out = theme::from(hex(seeds[which % 12]));
  if (which % 12 == 11 || which >= 36)
    out = out.contrast(theme::level::high);
  if (which % 36 >= 24)
    return out.with(light, ground, 0xffffff).with(danger, 0xb00020).partner(hex(0xffb300));
  if (which % 36 >= 12)
    return out.add(track, theme::mix(surface, text, 0.08).carries(text_soft))
        .add(lane, theme::distinct().clear_of(danger).readable_on(track, theme::for_marks));
  return out;
}
constexpr int recipes = 72;

double luminance_of(const shade& each) {
  return color::luminance(color::clip(color::convert<color::srgb_linear>(
      theme::tone{each.lightness / 1e5, each.chroma / 1e5, each.hue / 1e3})));
}
// The library's pairs of text whose contrast the theme of hex has, and these colors have not.
int missed(const theme::palette& rounded, const theme::basic_palette<shade>& colors) {
  int out = 0;
  for (const theme::requirement& each : theme::core_requirements)
    for (const theme::role& other : each.others) {
      const int a = colors.index(each.first), b = colors.index(other);
      const double needed = each.least.at(colors.wanted);
      out += each.what == theme::requirement::kind::contrast &&
             theme::contrast(rounded.value[a], rounded.value[b]) >= needed &&
             color::contrast_of_luminance(luminance_of(colors.value[a]),
                                          luminance_of(colors.value[b])) < needed;
    }
  return out;
}
// What a rule asked for in each role, before anything goes back to its hex.
theme::detail::settling unsettled(const theme::recipe& from, theme::mode shown) {
  using work = theme::detail::derivation<theme::detail::traced_hex>;
  auto out = theme::detail::nothing_yet<theme::detail::traced_hex>(from, shown);
  work way(from, out);
  for (int part = 0; part < work::core_parts; ++part)
    way.run(part);
  return theme::detail::settling(out);
}
std::string sheet_of(const theme::by_mode<theme::basic_palette<shade>>& colors) {
  std::string out(theme::write_css({}, colors[light], colors[dark]), ' ');
  theme::write_css(out, colors[light], colors[dark]);
  return out;
}
} // namespace

TEST_CASE("a color of 24 bits comes back from its decimals as itself") {
  CHECK_EQ(shade(hex(0x6d28d9)).css().view(), "oklch(0.49067 0.24123 292.581)");
  int others = 0;
  for (std::uint32_t code = 0; code < 0x1000000; code += 101)
    others += shade(hex(code)).rounded().code != code;
  CHECK_EQ(others, 0);
}

TEST_CASE("the decimals are written without zeros that say nothing") {
  CHECK_EQ(shade(hex(0xffffff)).css().view(), "oklch(1 0 0)");
  CHECK_EQ(shade(hex(0x000000)).css().view(), "oklch(0 0 0)");
  CHECK_EQ(shade(theme::tone{0.5, 0.018, 7.05}).css().view(), "oklch(0.5 0.018 7.05)");
  CHECK_EQ(shade(theme::tone{0.00004, 0.00101, 300}).css().view(), "oklch(0.00004 0.00101 300)");
}

TEST_CASE("chroma is rounded down, lightness to the nearest, and a hue stays in the circle") {
  const shade one(theme::tone{0.123456, 0.123459, 359.9996});
  CHECK_EQ(one.lightness, 12346);
  CHECK_EQ(one.chroma, 12345);
  CHECK_EQ(one.hue, 0);
  CHECK_EQ(shade(theme::tone{0.5, 0.1, -90.25}).hue, 269750);
  CHECK_EQ(shade(theme::tone{0.5, 0.1, 725}).hue, 5000);
  CHECK_EQ(shade(theme::tone{0.5, 0.000009, 90}).hue, 0); // a grey has none
}

TEST_CASE("each color rounds to that of the plain theme, whatever the recipe") {
  int finer = 0, all = 0;
  for (int i = 0; i < recipes; ++i) {
    const auto from = recipe_of(i);
    const auto rounded = theme::derive(from);
    const auto now = theme::derive_unrounded(from);
    for (const theme::mode shown : {light, dark}) {
      REQUIRE(now[shown].count == rounded[shown].count);
      for (int k = 0; k < now[shown].count; ++k) {
        CHECK(now[shown].who[k] == rounded[shown].who[k]);
        CHECK_EQ(now[shown].value[k].rounded().code, rounded[shown].value[k].code);
        finer += now[shown].value[k] != shade(rounded[shown].value[k]);
        ++all;
      }
    }
  }
  CHECK(finer * 10 > all * 7);
}

TEST_CASE("a color is what the rule asked for, and one that was given is the one given") {
  const auto now = theme::derive_unrounded(look);
  CHECK_EQ(now[light].find(ground)->css().view(), "oklch(0.972 0.006 292.581)"); // core_rules.hpp
  CHECK(*now[light].find(brand) == shade(hex(0x6d28d9)));
  CHECK(*now[light].find(accent) == shade(hex(0x6d28d9)));
  CHECK(*now[light].find(danger) == shade(hex(0xb00020)));
  CHECK(*now[light].find(on_accent) == shade(hex(0xffffff)));
  // The members of a set have one lightness, which 24 bits blur.
  for (int i = 1; i < lane.count; ++i)
    CHECK_EQ(now[dark].find(lane[i])->lightness, now[dark].find(lane[0])->lightness);
}

TEST_CASE("each contrast that the rounded colors have, the written decimals have") {
  int before = 0, after = 0;
  for (int i = 0; i < recipes; ++i) {
    const auto from = recipe_of(i);
    const auto rounded = theme::derive(from);
    const auto now = theme::derive_unrounded(from);
    for (const theme::mode shown : {light, dark}) {
      if (from.additions.count == 0)
        before += missed(rounded[shown], unsettled(from, shown).colors);
      after += missed(rounded[shown], now[shown]);
      theme::detail::settling::examination whole(from, now[shown]);
      for (int part = 0; part < whole.parts(from); ++part)
        CHECK(whole.run(part).ok());
    }
  }
  CHECK(before > 10); // so there was something to do
  CHECK_EQ(after, 0);
}

TEST_CASE("where the decimals of two rounded colors miss a contrast, one moves by a digit") {
  const auto from = recipe_of(10);
  const auto now = theme::derive_unrounded(from)[dark];
  const shade moved = *now.find(accent_text),
              hexes = shade(*theme::derive(from, dark).find(accent_text));
  CHECK_EQ(moved.lightness, hexes.lightness + 1);
  CHECK_EQ(moved.chroma, hexes.chroma);
  CHECK_EQ(moved.hue, hexes.hue);
}

TEST_CASE("a theme with faults is written too, with the colors that it has") {
  const auto from = theme::from(0x6d28d9)
                        .with(text_soft, 0x9a9a9a)
                        .with(on_accent, 0x6d28d8)
                        .with(text, 0x808080);
  const auto rounded = theme::derive(from);
  CHECK(!theme::check(from, rounded[light]).ok());
  const auto now = theme::derive_unrounded(from);
  for (const theme::mode shown : {light, dark})
    for (int k = 0; k < now[shown].count; ++k)
      CHECK_EQ(now[shown].value[k].rounded().code, rounded[shown].value[k].code);
  CHECK(*now[light].find(text_soft) == shade(hex(0x9a9a9a)));
  // Nor does the fault hide what the decimals of two others miss.
  for (int i = 0; i < 12; ++i) {
    const auto faulty = recipe_of(i).with(text_soft, 0x808080);
    for (const theme::mode shown : {light, dark})
      CHECK_EQ(missed(theme::derive(faulty, shown), theme::derive_unrounded(faulty)[shown]), 0);
  }
}

TEST_CASE("of each pair with a finding one color goes back to its hex, and never a given one") {
  const auto from = theme::from(0x6d28d9).with(danger, 0xb00020);
  auto work = unsettled(from, light);
  const auto before = work.colors;
  using kind = theme::detail::finding_kinds::kind;
  theme::detail::settling::examination::report found;
  found.add({.what = kind::contrast, .first = text, .second = ground, .needed = 1});
  found.add({.what = kind::contrast, .first = text, .second = surface, .needed = 1});
  found.add({.what = kind::contrast, .first = brand, .second = raised, .needed = 1});
  found.add({.what = kind::contrast, .first = brand, .second = danger, .needed = 1});
  work.take(from, found);
  CHECK(!work.done);
  CHECK(*work.colors.find(text) == shade(work.plain[work.colors.index(text)]));
  CHECK(*work.colors.find(text) != *before.find(text));
  for (const theme::role& each : {ground, surface, brand, danger})
    CHECK(*work.colors.find(each) == *before.find(each));
}

TEST_CASE("after more findings than a report holds, every color is that of its hex") {
  auto work = unsettled(theme::from(0x6d28d9), light);
  theme::detail::settling::examination::report found;
  found.more = 1;
  work.take(theme::from(0x6d28d9), found);
  CHECK(!work.done);
  for (int i = 0; i < work.colors.count; ++i)
    CHECK(work.colors.value[i] == shade(work.plain[i]));
  work.take(theme::from(0x6d28d9), found);
  CHECK(work.done);
}

TEST_CASE("the compiler writes the sheet that the running program writes") {
  volatile std::uint32_t seed = 0x6d28d9;
  theme::recipe hidden = look;
  hidden.seed = hex(std::uint32_t{seed});
  const auto now = theme::derive_unrounded(hidden);
  constexpr std::string_view sheet = theme::css_sheet<exact>;
  CHECK(sheet == sheet_of(now));
  for (int i = 0; i < now[dark].count; ++i)
    CHECK(night.colors.value[i] == now[dark].value[i]);
  CHECK(exact[lane[2]][dark] == night[lane[2]]);
  CHECK(exact[accent][light].rounded() == plain[accent][light]);
}

TEST_CASE("a sheet in oklch() has the roles that it is asked for") {
  constexpr std::string_view sheet = theme::css_sheet<exact, ground, on_accent>;
  CHECK_EQ(sheet, ":root{color-scheme:light dark;--ground:oklch(0.972 0.006 292.581);"
                  "--on-accent:oklch(1 0 0);}\n"
                  "@media(prefers-color-scheme:dark){:root{--ground:oklch(0.165 0.014 292.581);"
                  "--on-accent:oklch(1 0 0);}}\n");
}
