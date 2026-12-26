// Themes for screens with more colors than sRGB (given.hpp, derive_wide, wide.hpp): what a color
// given is on each kind of screen, that a theme holds on all of them, and that it differs from
// the plain one where a person sees it.
#include <cmath>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/check.hpp>
#include <vtr/theme/repair.hpp>
#include <vtr/theme/unrounded.hpp>
#include <vtr/theme/wide.hpp>

namespace theme = vtr::theme;
namespace color = vtr::color;
using namespace theme::roles;
using theme::dark, theme::gamut, theme::given_color, theme::hex, theme::light;
using theme::p3_shade, theme::rec2020_shade;

namespace {
constexpr theme::role track{"track"};
constexpr theme::role_set lane{"lane", 5};

constexpr given_color green = theme::p3(0x00c26e);
constexpr given_color strong = theme::oklch(0.70165, 0.31871, 158.12); // Rec. 2020 has it
constexpr auto look = theme::from(green);
constexpr theme::checked<look> colors;
constexpr theme::unrounded<look, light> exact;
constexpr auto loud =
    theme::from(strong)
        .contrast(theme::level::high)
        .add(track, theme::mix(surface, text, 0.08).carries(text_soft))
        .add(lane, theme::categories().clear_of(danger).readable_on(track, theme::for_marks));
constexpr theme::checked<loud> loud_colors;

template <class Space>
bool in_space(const theme::tone& each) {
  for (const double v : color::convert<Space>(each).c)
    if (v < -2e-3 || v > 1 + 2e-3)
      return false;
  return true;
}
// Oklab, worked out here and not by the engine.
double distance(const theme::tone& one, const theme::tone& other) {
  return color::delta_e_ok(color::convert<color::oklab>(one), color::convert<color::oklab>(other));
}

// The contrast of two colors, cut channel by channel to what a space has.
template <class Linear>
double contrast_in(const theme::tone& one, const theme::tone& other) {
  return color::contrast_of_luminance(color::luminance(color::clip(color::convert<Linear>(one))),
                                      color::luminance(color::clip(color::convert<Linear>(other))));
}
template <class Color>
double least_contrast(const Color& one, const Color& other) {
  const theme::tone a = one.exact(), b = other.exact();
  double least = contrast_in<color::srgb_linear>(a, b);
  const double p3 = contrast_in<color::display_p3_linear>(a, b);
  least = p3 < least ? p3 : least;
  if constexpr (std::is_same_v<Color, rec2020_shade>) {
    const double wide = contrast_in<color::rec2020_linear>(a, b);
    least = wide < least ? wide : least;
  }
  return least;
}
// How many of the library's pairs of text miss their contrast on some screen, and the least.
template <class Color>
int missed(const theme::basic_palette<Color>& of) {
  int out = 0;
  for (const theme::requirement& each : theme::core_requirements)
    if (each.what == theme::requirement::kind::contrast)
      for (const theme::role& other : each.others)
        out += least_contrast(*of.find(each.first), *of.find(other)) <
               each.least.at(of.wanted) - 5e-3; // the slack of a color at the edge
  return out;
}

// The same of the 24 bits that remain of a color where every channel is cut to sRGB: as they are,
// without any slack.
template <class Color>
int missed_in_bytes(const theme::basic_palette<Color>& of) {
  const auto bytes = [&](const theme::role& who) {
    return hex{color::encode<color::b8g8r8x8>(color::convert<color::srgb>(of.find(who)->exact()))};
  };
  int out = 0;
  for (const theme::requirement& each : theme::core_requirements)
    if (each.what == theme::requirement::kind::contrast)
      for (const theme::role& other : each.others)
        out += theme::contrast(bytes(each.first), bytes(other)) < each.least.at(of.wanted);
  return out;
}

template <class Color, class Narrower>
bool same(const theme::basic_palette<Color>& one, const theme::basic_palette<Narrower>& other,
          const theme::role& who) {
  return *one.find(who) == Color(*other.find(who));
}
} // namespace

TEST_CASE("a color is of the first gamut that has it, and keeps its digits") {
  CHECK(given_color(0x6d28d9).widest == gamut::srgb);
  CHECK(!given_color(0x6d28d9).fine);
  CHECK(green.widest == gamut::p3);
  CHECK_EQ(green.css().view(), "oklch(0.70165 0.22602 158.12)");
  CHECK_EQ(green.value.code, 0x00c06fu);
  CHECK(strong.widest == gamut::rec2020);
  CHECK_EQ(strong.css().view(), "oklch(0.70165 0.31871 158.12)");
  CHECK(theme::rec2020(0x20c04a).widest == gamut::rec2020);
  CHECK(theme::oklch(0.70165, 0.4, 158.12).widest == gamut::none);
  CHECK(theme::oklch(1.2, 0.1, 158).widest == gamut::none);
  CHECK(theme::oklch(0.5, -0.1, 158).widest == gamut::none);
  // One that sRGB has too, however it is given.
  const given_color plain = theme::p3(0x808080);
  CHECK(plain.widest == gamut::srgb);
  CHECK_EQ(plain.value.code, 0x808080u);
  const given_color fine = theme::oklch(0.6, 0.1, 40);
  CHECK(fine.widest == gamut::srgb);
  CHECK_EQ(fine.css().view(), "oklch(0.6 0.1 40)");
}

template <class Gamut>
int changed_by_fitting() {
  using shade = theme::basic_shade<Gamut>;
  int changed = 0;
  const auto look_at = [&](std::uint32_t code) {
    const auto of_bytes = color::decode<color::b8g8r8x8, Gamut, double>(code);
    const shade value{color::convert<color::oklch>(of_bytes)};
    changed += shade::fitted(value.exact()) == value ? 0 : 1;
  };
  for (std::uint32_t r = 0; r < 256; r += 15)
    for (std::uint32_t g = 0; g < 256; g += 15)
      for (std::uint32_t b = 0; b < 256; b += 15)
        look_at(r << 16 | g << 8 | b);
  for (std::uint32_t g = 0; g < 40; g += 2) // beside pure blue
    for (std::uint32_t b = 1; b < 256; b += 2)
      look_at(g << 8 | b);
  return changed;
}

TEST_CASE("a color that a screen has is fitted to it unchanged, in all its decimals") {
  CHECK_EQ(changed_by_fitting<color::srgb>(), 0);
  CHECK_EQ(changed_by_fitting<color::display_p3>(), 0);
  CHECK_EQ(changed_by_fitting<color::rec2020>(), 0);
}

TEST_CASE("a color that a screen does not have is its nearest there") {
  const theme::tone wanted = strong.exact.exact();
  const auto on_p3 = strong.in<p3_shade>();
  CHECK(in_space<color::display_p3>(on_p3.exact()));
  CHECK(!in_space<color::srgb>(on_p3.exact()));
  const auto nearest = color::gamut_map<color::display_p3>(wanted);
  CHECK(distance(on_p3.exact(), color::convert<color::oklch>(nearest)) < 1e-4);
  CHECK(strong.in<rec2020_shade>().exact() == wanted);
}

TEST_CASE("a recipe has a theme for each gamut up to the first with all its colors") {
  CHECK(theme::from(0x6d28d9).widest() == gamut::srgb);
  CHECK(theme::from(theme::p3(0x808080)).widest() == gamut::srgb);
  CHECK(look.widest() == gamut::p3);
  CHECK(loud.widest() == gamut::rec2020);
  CHECK(theme::from(0x6d28d9).partner(green).widest() == gamut::p3);
  CHECK(look.with(dark, danger, strong).widest() == gamut::rec2020);
  const auto of = theme::derive_wide(look);
  CHECK(of.in_light.widest == gamut::p3);
  CHECK_EQ(of.in_light.p3.count, of.in_light.srgb.count);
  CHECK_EQ(of.in_light.rec2020.count, 0);
}

TEST_CASE("the sRGB theme of a wide recipe is that of the nearest color") {
  const auto wide = theme::derive_wide(look), plain = theme::derive_wide(theme::from(green.value));
  for (const theme::mode shown : {light, dark})
    for (int i = 0; i < plain[shown].srgb.count; ++i)
      CHECK_EQ(wide[shown].srgb.value[i].code, plain[shown].srgb.value[i].code);
}

TEST_CASE("many wide themes are good, and readable where a screen has fewer colors") {
  std::mt19937 any(11);
  int of_p3 = 0, of_rec2020 = 0;
  while (of_p3 < 250 || of_rec2020 < 250) {
    const auto code = static_cast<std::uint32_t>(any() & 0xffffff);
    const given_color seed = of_p3 < 250 ? theme::p3(code) : theme::rec2020(code);
    if (seed.widest != (of_p3 < 250 ? gamut::p3 : gamut::rec2020))
      continue;
    ++(of_p3 < 250 ? of_p3 : of_rec2020);
    auto from = theme::from(seed).partner(static_cast<theme::harmony>(any() & 3));
    if (any() % 4 == 0)
      from = from.contrast(theme::level::high);
    const auto all = theme::derive_wide(from);
    for (const theme::mode shown : {light, dark}) {
      const auto& p3 = all[shown].p3;
      CHECK(theme::check(from, all[shown].srgb).ok());
      CHECK(theme::check(from, p3).ok());
      CHECK_EQ(missed(p3), 0);
      for (int i = 0; i < p3.count; ++i)
        CHECK(in_space<color::display_p3>(p3.value[i].exact()));
      if (seed.widest != gamut::rec2020)
        continue;
      const auto& widest = all[shown].rec2020;
      CHECK(theme::check(from, widest).ok());
      CHECK_EQ(missed(widest), 0);
      CHECK(*widest.find(brand) == rec2020_shade(seed.exact));
    }
  }
}

TEST_CASE("a wide theme is readable in the 24 bits that sRGB has of it") {
  std::mt19937 any(7);
  int of_p3 = 0, of_rec2020 = 0;
  while (of_p3 < 1500 || of_rec2020 < 1500) {
    const auto code = static_cast<std::uint32_t>(any() & 0xffffff);
    const given_color seed = of_p3 < 1500 ? theme::p3(code) : theme::rec2020(code);
    if (seed.widest != (of_p3 < 1500 ? gamut::p3 : gamut::rec2020))
      continue;
    ++(of_p3 < 1500 ? of_p3 : of_rec2020);
    auto from = theme::from(seed).partner(static_cast<theme::harmony>(any() & 3));
    if (any() % 4 == 0)
      from = from.contrast(theme::level::high);
    const auto all = theme::derive_wide(from);
    for (const theme::mode shown : {light, dark}) {
      CHECK_EQ(missed_in_bytes(all[shown].p3), 0);
      if (seed.widest == gamut::rec2020) {
        CHECK_EQ(missed_in_bytes(all[shown].rec2020), 0);
        CHECK(theme::check(from, all[shown].rec2020).ok());
      } else {
        CHECK(theme::check(from, all[shown].p3).ok());
      }
    }
  }
}

TEST_CASE("a fill has one text for the color itself and for its bytes in sRGB") {
  // White is readable on the first and black on the second, and neither on both.
  const p3_shade fill = theme::p3(0xdb1700).in<p3_shade>();
  const hex cut = fill.rounded();
  const p3_shade white(hex{0xffffff}), black(hex{0x000000});
  REQUIRE(theme::contrast(cut, hex{0xffffff}) < 4.5);
  REQUIRE(theme::contrast(cut, hex{0x000000}) >= 4.5);
  REQUIRE(theme::contrast(white, fill) < 4.5);
  REQUIRE(theme::contrast(black, fill) < 4.5);
  CHECK(!theme::detail::carries_text(fill, 4.5));
  const auto from = theme::from(theme::p3(0xdb1700));
  const auto of = theme::derive_wide(from, light);
  CHECK(theme::check(from, of.p3).ok());
}

TEST_CASE("the contrast of two wide colors is that of their bytes where that is less") {
  int less = 0;
  std::mt19937 any(9);
  for (int i = 0; i < 200; ++i) {
    const p3_shade one = theme::p3(static_cast<std::uint32_t>(any() & 0xffffff)).in<p3_shade>();
    const p3_shade other = theme::p3(static_cast<std::uint32_t>(any() & 0xffffff)).in<p3_shade>();
    const double bytes = theme::contrast(one.rounded(), other.rounded());
    CHECK(theme::contrast(one, other) <= bytes);
    less += theme::contrast(one, other) == bytes;
  }
  CHECK(less > 20);
}

TEST_CASE("a shade is readable on more grounds than are kept, in their bytes too") {
  std::mt19937 any(13);
  p3_shade grounds[theme::detail::needed_contrasts<p3_shade>::kept + 1];
  for (p3_shade& each : grounds)
    each = p3_shade(hex{0xffffff});
  for (int i = 0; i < 300; ++i) {
    const p3_shade like = theme::p3(static_cast<std::uint32_t>(any() & 0xffffff)).in<p3_shade>();
    // The last is the hardest, for a color that is darker than all.
    grounds[theme::detail::needed_contrasts<p3_shade>::kept] =
        theme::p3(0xc0c0c0 | static_cast<std::uint32_t>(any() & 0x3f3f3f)).in<p3_shade>();
    const p3_shade found =
        theme::detail::readable_shade(like, std::span<const p3_shade>(grounds), 4.5);
    for (const p3_shade& each : grounds)
      CHECK(theme::contrast(found.rounded(), each.rounded()) >= 4.5);
  }
}

TEST_CASE("wide surfaces that follow a given one leave room for a text, rounding and all") {
  std::mt19937 any(17);
  std::uniform_real_distribution<double> part(0, 1);
  for (int i = 0; i < 1500; ++i) {
    const given_color page =
        theme::oklch(0.5 + 0.3 * part(any), 0.4 * part(any), 360 * part(any)).in<p3_shade>();
    // Of a few pages the color itself takes white and its bytes black, and no text is right.
    if (page.widest != gamut::p3 || !theme::detail::carries_text(page.in<p3_shade>(), 4.5))
      continue;
    const theme::mode shown = any() & 1 ? light : dark;
    const auto from = theme::from(green).with(shown, ground, page);
    for (const auto& each : theme::check(from, theme::derive_wide(from, shown).p3))
      CHECK(each.first != text);
  }
  // Where the usual step up from the page leaves white just enough, and its bytes not.
  for (const given_color page :
       {theme::oklch(0.54589, 0.25185, 28.681), theme::oklch(0.50668, 0.17895, 136.617)})
    for (const theme::role& who : {ground, surface, raised})
      for (const theme::mode shown : {light, dark}) {
        const auto from = theme::from(0x6d28d9).with(shown, who, page);
        for (const auto& each : theme::check(from, theme::derive_wide(from, shown).p3))
          CHECK(each.first != text);
      }
}

TEST_CASE("a fill keeps the color that was given, and its text gives way") {
  std::mt19937 any(5);
  int fills = 0, kept = 0;
  while (fills < 300) {
    const given_color seed = theme::p3(static_cast<std::uint32_t>(any() & 0xffffff));
    if (seed.widest != gamut::p3)
      continue;
    const auto of = theme::derive_wide(theme::from(seed), light);
    // Where the sRGB theme did not have to move the fill. Also a color that is hardly beyond
    // sRGB: the button has it to the digit, and not its nearest there.
    if (*of.srgb.find(accent) != *of.srgb.find(brand))
      continue;
    ++fills;
    kept += *of.p3.find(accent) == *of.p3.find(brand);
  }
  CHECK(kept >= 290);
}

TEST_CASE("a wide theme differs where a person sees it, and nowhere by a trace") {
  const auto of = theme::derive_wide(look, light);
  for (const theme::role& who : {ground, surface, raised, text, text_soft, border, outline, success,
                                 warning, danger, info, on_accent, accent_tint})
    CHECK(same(of.p3, of.srgb, who));
  for (const theme::role& who : {brand, accent, accent_hover, accent_text, focus})
    CHECK(!same(of.p3, of.srgb, who));
  // A trace is there only for a rule that the narrower color would break.
  std::mt19937 any(3);
  int different = 0, traces = 0;
  for (int i = 0; i < 700; ++i) {
    const given_color seed = theme::p3(static_cast<std::uint32_t>(any() & 0xffffff));
    if (seed.widest != gamut::p3)
      continue;
    const auto each = theme::derive_wide(theme::from(seed), dark);
    for (int k = 2; k < each.p3.count; ++k) {
      const p3_shade before(each.srgb.value[k]);
      if (each.p3.value[k] == before)
        continue;
      // A fill in the color that was picked is that color exactly, and so are its steps.
      bool follows =
          each.p3.who[k].name.ends_with("-hover") || each.p3.who[k].name.ends_with("-active");
      for (int earlier = 0; earlier < k; ++earlier)
        follows = follows || each.p3.value[earlier] == each.p3.value[k];
      if (follows)
        continue;
      ++different;
      traces += distance(each.p3.value[k].exact(), before.exact()) < 0.02;
    }
  }
  CHECK(different > 150);
  CHECK(traces * 5 < different);
}

TEST_CASE("the theme for Rec. 2020 differs from that for P3 by no trace either") {
  // The same color for both, but one that starts anew from sRGB has it a trace beside.
  std::mt19937 any(7);
  int different = 0, traces = 0;
  for (int i = 0; i < 200; ++i) {
    const given_color seed = theme::rec2020(static_cast<std::uint32_t>(any() & 0xffffff));
    if (seed.widest != gamut::rec2020)
      continue;
    const auto of = theme::derive_wide(theme::from(seed), dark);
    for (const theme::role& who : {accent_tint, second_tint, accent_text, second_text, focus}) {
      const theme::tone wide = of.rec2020.find(who)->exact(), p3 = of.p3.find(who)->exact();
      if (*of.rec2020.find(who) == rec2020_shade(*of.p3.find(who)))
        continue;
      ++different;
      traces += distance(wide, p3) < 0.02;
    }
  }
  CHECK(different > 20);
  CHECK(traces * 4 < different);
}

TEST_CASE("the partner of a wide color is as light as in sRGB, and stronger") {
  // Among the hues are those of a partner that is strongest at another lightness in P3, or whose
  // seed has a slightly other hue as the nearest color of sRGB.
  for (int hue = 0; hue < 360; hue += 5)
    for (const bool beyond : {false, true}) {
      const given_color strongest = theme::oklch(0.6, 0.4, hue);
      const auto of = theme::derive_wide(beyond ? theme::from(strongest.in<rec2020_shade>())
                                                : theme::from(strongest.in<p3_shade>()),
                                         dark);
      const double plain = theme::tone_of(*of.srgb.find(partner))[0];
      CHECK(std::abs(of.p3.find(partner)->exact()[0] - plain) < 1e-4);
      if (of.widest == gamut::rec2020)
        CHECK(std::abs(of.rec2020.find(partner)->exact()[0] - plain) < 1e-4);
    }
  const auto of = theme::derive_wide(look, light);
  CHECK(of.p3.find(partner)->exact()[1] > theme::tone_of(*of.srgb.find(partner))[1] + 0.03);
}

TEST_CASE("the partner of the widest theme is had without the theme") {
  for (const auto turn : {theme::harmony::analogous, theme::harmony::triad,
                          theme::harmony::split_complement, theme::harmony::complement}) {
    const auto from = look.partner(turn), beyond = loud.partner(turn),
               plain = theme::from(0x6d28d9).partner(turn);
    CHECK_EQ(theme::widest_partner_of(from).css().view(),
             theme::derive_wide(from, light).p3.find(partner)->css().view());
    // The last step of a theme beyond P3 begins at that of P3, which this call leaves out.
    CHECK(distance(theme::widest_partner_of(beyond).exact.exact(),
                   theme::derive_wide(beyond, dark).rec2020.find(partner)->exact()) < 0.02);
    CHECK_EQ(theme::widest_partner_of(plain).value.code, theme::partner_of(plain).code);
    CHECK(!theme::widest_partner_of(plain).fine);
  }
  CHECK_EQ(theme::widest_partner_of(look.partner(strong)).css().view(), strong.css().view());
}

TEST_CASE("a set has its sRGB colors on every screen") {
  const auto of = theme::derive_wide(loud, light);
  for (int i = 0; i < lane.count; ++i) {
    CHECK(same(of.p3, of.srgb, lane[i]));
    CHECK(same(of.rec2020, of.srgb, lane[i]));
  }
  // But for a member that the program gave.
  const auto chosen = theme::derive_wide(loud.with(lane[2], theme::p3(0xff5a1f)), light);
  CHECK(!same(chosen.p3, chosen.srgb, lane[2]));
  CHECK(same(chosen.p3, chosen.srgb, lane[1]));
}

TEST_CASE("a wide color for one role in one mode changes that mode alone") {
  const auto from = theme::from(0x6d28d9).with(dark, danger, theme::p3(0xff3b30));
  const auto of = theme::derive_wide(from);
  // But for the partner that the theme finds, which is stronger where a screen has more.
  for (const theme::role& who : {ground, text, brand, accent, accent_text, danger, danger_text,
                                 success, warning, info, focus})
    CHECK(same(of.in_light.p3, of.in_light.srgb, who));
  CHECK_EQ(of.in_dark.p3.find(danger)->css().view(), theme::p3(0xff3b30).css().view());
  CHECK(same(of.in_dark.p3, of.in_dark.srgb, accent));
  CHECK(theme::check(from, of.in_dark.p3).ok());
}

TEST_CASE("a wide partner is given to the theme as it is") {
  const auto from = theme::from(0x0f766e).partner(green);
  const auto of = theme::derive_wide(from, light);
  CHECK_EQ(of.p3.find(partner)->css().view(), green.css().view());
  CHECK_EQ(of.p3.find(second)->css().view(), green.css().view());
  CHECK(same(of.p3, of.srgb, accent));
}

TEST_CASE("what the compiler makes for a screen is what the program makes") {
  const auto same_colors = [](const auto& one, const auto& other) {
    REQUIRE(one.count == other.count);
    for (int i = 0; i < one.count; ++i)
      CHECK(one.value[i] == other.value[i]);
  };
  const auto of = theme::derive_wide(look);
  same_colors(theme::on<color::display_p3, colors>.in_light.colors, of.in_light.p3);
  same_colors(theme::on<color::display_p3, colors>.in_dark.colors, of.in_dark.p3);
  const auto both = theme::derive_wide(loud);
  same_colors(theme::on<color::display_p3, loud_colors>.in_light.colors, both.in_light.p3);
  same_colors(theme::on<color::rec2020, loud_colors>.in_light.colors, both.in_light.rec2020);
  same_colors(theme::on<color::rec2020, loud_colors>.in_dark.colors, both.in_dark.rec2020);
  same_colors(theme::on<color::display_p3, exact>.colors,
              theme::derive_wide_unrounded(look).in_light.p3);
}

TEST_CASE("a screen beyond what a recipe needs has the colors of its widest theme") {
  constexpr p3_shade there = theme::on<color::display_p3, colors>[accent][light];
  constexpr rec2020_shade beyond = theme::on<color::rec2020, colors>[accent][light];
  CHECK_EQ(there.css().view(), green.css().view());
  CHECK_EQ(beyond.css().view(), green.css().view());
  constexpr theme::shade least = theme::on<color::srgb, colors>[accent][light];
  CHECK_EQ(least.rounded().code, colors[accent][light].code);
  const auto light_of = there.as<color::display_p3, float>();
  CHECK(light_of[1] > 0.75f && light_of[1] < 0.77f);
}

TEST_CASE("the unrounded theme for wider screens starts from the unrounded colors") {
  const auto of = theme::derive_wide_unrounded(look);
  CHECK(same(of.in_light.p3, of.in_light.srgb, ground));
  CHECK(of.in_light.srgb.find(ground)->rounded() == colors[ground][light]);
  CHECK(theme::check(look, of.in_light.p3).ok());
  CHECK_EQ(missed(of.in_light.p3), 0);
  // A color that sRGB has, given with its digits, keeps them there.
  const auto fine = theme::derive_unrounded(theme::from(theme::oklch(0.6, 0.1, 40)));
  CHECK_EQ(fine.in_light.find(brand)->css().view(), "oklch(0.6 0.1 40)");
}

TEST_CASE("the fingerprint covers the wider themes of the seeds, and is as before without") {
  CHECK_EQ(theme::fingerprint(theme::from(0x6d28d9)), 0x7d9e8796u);
  CHECK(theme::fingerprint(look) != theme::fingerprint(theme::from(green.value)));
  CHECK(theme::fingerprint(loud) != theme::fingerprint(theme::from(strong.in<p3_shade>())));
  // Not an override: only what comes from the seeds.
  CHECK_EQ(theme::fingerprint(theme::from(0x6d28d9).with(danger, green)), 0x7d9e8796u);
  // The compiler has the same, or this would not compile.
  CHECK_EQ(theme::fingerprint(look), 0xc8630d9eu);
  static constexpr auto saved = theme::from(green).expect(0xc8630d9e);
  constexpr theme::checked<saved> kept;
  CHECK_EQ(kept[brand][light].code, green.value.code);
}

TEST_CASE("a finding on a wide screen says when only fewer colors bring it") {
  const auto from = theme::from(0x6d28d9).with(dark, accent_text, theme::p3(0xfb328a));
  const auto of = theme::derive_wide(from, dark);
  CHECK(theme::check(from, of.srgb).ok());
  const auto found = theme::check(from, of.p3);
  REQUIRE(!found.ok());
  CHECK_EQ(theme::describe(found.items[0]).view(),
           "accent-text oklch(0.67762 0.27957 1.767) on raised oklch(0.25016 0.0189 294.16): "
           "contrast 4.30 on a screen with fewer colors, needs 4.5; "
           "oklch(0.69698 0.26963 1.767) has it");
  const auto other = theme::from(0x6d28d9).with(dark, accent_text, theme::p3(0x109d4a));
  const auto own = theme::check(other, theme::derive_wide(other, dark).p3);
  REQUIRE(!own.ok());
  CHECK(theme::describe(own.items[0]).view().find("fewer") == std::string_view::npos);
}

TEST_CASE("a repair makes the theme good for every kind of screen") {
  const auto from = theme::from(0x6d28d9).with(dark, accent_text, theme::p3(0xfb328a));
  const auto better = theme::repair(from, dark, accent_text);
  REQUIRE(better.has_value());
  CHECK(better->value.widest == gamut::p3);
  CHECK(better->moved > 0 && better->moved < 0.06);
  const auto mended = from.instead(dark, accent_text, better->value);
  const auto of = theme::derive_wide(mended, dark);
  CHECK(theme::check(mended, of.srgb).ok());
  CHECK(theme::check(mended, of.p3).ok());
  // The same for the one finding, which only the wide theme has.
  const auto about = theme::check(from, theme::derive_wide(from, dark).p3).items[0];
  const auto one = theme::repair(from, dark, accent_text, about);
  REQUIRE(one.has_value());
  CHECK_EQ(one->value.css().view(), better->value.css().view());
}

TEST_CASE("a repair of one finding brings no other on any kind of screen") {
  // The button is lost on the page. A little lighter, and it would be lost on the card.
  const auto from = look.with(dark, accent, 0x111111);
  const auto lost = [](const theme::recipe& of) {
    int out = 0;
    for (const auto& each : theme::check(of, theme::derive_wide(of, dark).p3))
      out += each.what == theme::finding::kind::unseen && each.first == accent;
    return out;
  };
  REQUIRE(lost(from) == 1);
  CHECK_EQ(lost(from.instead(dark, accent, 0x151515)), 1);
  const auto found = theme::check(from, theme::derive_wide(from, dark).p3);
  for (const auto& each : found)
    if (each.what == theme::finding::kind::unseen) {
      const auto better = theme::repair(from, dark, accent, each);
      REQUIRE(better.has_value());
      CHECK_EQ(lost(from.instead(dark, accent, better->value)), 0);
    }
}

TEST_CASE("a remark on a wide theme gives the color as C++ writes it") {
  // A pale color is lost on the page: the button is a darker shade.
  const auto from = theme::from(theme::p3(0xeaffc0));
  REQUIRE(from.widest() == gamut::p3);
  const auto of = theme::derive_wide(from, light);
  bool said = false;
  for (const auto& each : theme::remarks(from, of.p3))
    said = said || theme::describe(each).view().find(".with(accent, theme::oklch(0.9") !=
                       std::string_view::npos;
  CHECK(said);
}

TEST_CASE("two wide colors are as far apart as a person with any vision sees them there") {
  // One color for sRGB, where every channel ends, and two for P3.
  const p3_shade one = theme::p3(0x00ff00).in<p3_shade>();
  const p3_shade other(theme::tone_of(one.rounded()));
  CHECK(distance(one.exact(), other.exact()) > 0.05);
  CHECK(theme::difference(one, other) > 0.05);
  // To a dichromat sRGB's green is inside, and P3's not cut to it.
  const auto cut = color::convert<color::oklab>(
      color::clip(color::simulate(one.as<color::srgb_linear>(), theme::vision::tritan)));
  const auto seen = theme::detail::sight_of(one, theme::vision::tritan);
  CHECK(color::delta_e_ok(cut, seen) > 1e-3);
}

namespace {
// The least distance, for any vision, of two colors that a screen cut to its gamut.
template <class Linear>
double least_cut_distance(const theme::tone& one, const theme::tone& other) {
  const auto a = color::convert<color::srgb_linear>(color::clip(color::convert<Linear>(one)));
  const auto b = color::convert<color::srgb_linear>(color::clip(color::convert<Linear>(other)));
  double least = 2;
  for (const auto who : theme::detail::sights::each) {
    const auto seen = [&](const auto& each) {
      return color::convert<color::oklab>(
          color::clip(color::convert<Linear>(color::simulate(each, who))));
    };
    const double now = color::delta_e_ok(seen(a), seen(b));
    least = now < least ? now : least;
  }
  return least;
}
// How many of the pairs that everybody has to tell apart are nearer on a screen with `Linear`.
template <class Linear, class Color>
int near_when_cut(const theme::basic_palette<Color>& of) {
  int out = 0;
  for (const theme::requirement& each : theme::core_requirements)
    if (each.what == theme::requirement::kind::apart)
      for (const theme::role& other : each.others)
        out += least_cut_distance<Linear>(of.find(each.first)->exact(), of.find(other)->exact()) <
               each.distance;
  return out;
}
} // namespace

TEST_CASE("the status colors of a wide theme stay apart where a screen cuts them") {
  std::mt19937 random(7);
  int wide = 0, near_in_p3 = 0, near_in_srgb = 0;
  for (int i = 0; i < 240; ++i) {
    const auto code = static_cast<std::uint32_t>(random() & 0xffffff);
    const given_color seed = i % 2 == 0 ? theme::p3(code) : theme::rec2020(code);
    const auto all = theme::derive_wide(theme::from(seed));
    for (const theme::mode shown : {light, dark}) {
      if (seed.widest == gamut::srgb)
        continue;
      near_in_srgb += near_when_cut<color::srgb_linear>(all[shown].p3);
      if (seed.widest != gamut::rec2020)
        continue;
      ++wide;
      near_in_srgb += near_when_cut<color::srgb_linear>(all[shown].rec2020);
      near_in_p3 += near_when_cut<color::display_p3_linear>(all[shown].rec2020);
    }
  }
  CHECK(wide > 100);
  CHECK_EQ(near_in_srgb, 0);
  CHECK_EQ(near_in_p3, 0);
}

TEST_CASE("status colors that a program gives stay, however near they are") {
  const hex red = 0xc02030, other_red = 0xc02838;
  const auto of = theme::derive_wide(look.with(danger, red).with(info, other_red), light).p3;
  CHECK(theme::difference(*of.find(info), *of.find(danger)) < 0.05);
  CHECK(of.find(danger)->rounded() == red);
  CHECK(of.find(info)->rounded() == other_red);
}
