// From a recipe to colors (derive.hpp, checked.hpp): the rules, overrides and additions, and
// that thousands of brand colors give themes without a finding.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <span>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/check.hpp>
#include <vtr/theme/checked.hpp>
#include <vtr/theme/derive.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;
using theme::dark, theme::light;
using theme::hex;

namespace {
inline constexpr theme::role track{"track"}, note{"note"};
inline constexpr theme::role_set lane{"lane", 6}, ended{"ended", 6};

inline constexpr theme::recipe look =
    theme::from(0x6d28d9)
        .add(track, theme::mix(surface, text, 0.08))
        .add(lane, theme::categories().clear_of(danger).readable_on(track, theme::for_marks))
        .add(ended, theme::mix(lane, track, 0.5));

hex color(const theme::palette& from, const theme::role& who) {
  const auto found = from.find(who);
  REQUIRE(found.has_value());
  return *found;
}
double lightness(hex value) { return theme::tone_of(value)[0]; }
double chroma(hex value) { return theme::tone_of(value)[1]; }
double hue_off(hex one, hex other) {
  const double off = std::fabs(theme::tone_of(one)[2] - theme::tone_of(other)[2]);
  return off > 180 ? 360 - off : off;
}
hex derived(std::uint32_t seed, const theme::role& who, theme::mode shown = light) {
  return color(theme::derive(theme::from(hex(seed)), shown), who);
}

// The colors that two palettes do not share, both having the same roles.
int differing(const theme::palette& one, const theme::palette& other) {
  REQUIRE(one.count == other.count);
  int count = 0;
  for (int i = 0; i < one.count; ++i)
    count += one.value[i] != other.value[i];
  return count;
}

// A brand color for each number: the corners and edges of the cube, then scattered ones.
hex seed_of(unsigned i) {
  if (i < 125)
    return (i % 5 * 255 / 4) << 16 | (i / 5 % 5 * 255 / 4) << 8 | (i / 25 * 255 / 4);
  std::uint32_t mixed = i * 2654435761u;
  mixed = (mixed ^ mixed >> 15) * 2246822519u;
  return mixed >> 8;
}
} // namespace

TEST_CASE("the brand and a second color are in the theme exactly as given") {
  const auto both = theme::from(0x6d28d9).partner(0xffb300);
  for (const theme::mode shown : {light, dark}) {
    const auto colors = theme::derive(both, shown);
    CHECK_EQ(color(colors, brand).code, 0x6d28d9u);
    CHECK_EQ(color(colors, partner).code, 0xffb300u);
    CHECK_EQ(color(colors, accent).code, 0x6d28d9u);
  }
}

TEST_CASE("the partner lies where the harmony says, unless that is the red of danger") {
  const hex seed = 0x1e88e5;
  const auto off = [&](theme::harmony where) {
    return hue_off(seed, color(theme::derive(theme::from(seed).partner(where), light), partner));
  };
  CHECK(std::fabs(off(theme::harmony::analogous) - 30) < 4);
  CHECK(std::fabs(off(theme::harmony::complement) - 180) < 4);
  CHECK_EQ(theme::degrees_of(theme::harmony::triad), 120.0);
  // A third of the way round from this blue is a red: it is kept 32 degrees from danger's.
  const hex third =
      color(theme::derive(theme::from(seed).partner(theme::harmony::triad), light), partner);
  const double red = std::fabs(theme::tone_of(third)[2] - 26);
  CHECK(std::fmin(red, 360 - red) > 29);
}

TEST_CASE("the partner alone is the one of the whole theme, in both modes") {
  for (const hex brand_color : {hex(0x6d28d9), hex(0xdc2626), hex(0x808080), hex(0xffd000)}) {
    for (const auto where : {theme::harmony::analogous, theme::harmony::triad,
                             theme::harmony::split_complement, theme::harmony::complement}) {
      const auto asked = theme::from(brand_color).partner(where).with(accent, 0x123456);
      CHECK_EQ(theme::partner_of(asked).code, color(theme::derive(asked, light), partner).code);
      CHECK_EQ(theme::partner_of(asked).code, color(theme::derive(asked, dark), partner).code);
    }
    CHECK_EQ(theme::partner_of(theme::from(brand_color).partner(0x0ea5e9)).code, 0x0ea5e9u);
  }
}

TEST_CASE("a grey brand has a partner with a color") {
  CHECK(chroma(derived(0x808080, partner)) > 0.08);
  CHECK(std::fabs(theme::tone_of(derived(0x808080, partner))[2] - 250) < 5);
  // One that leans to a hue has a partner of that hue.
  CHECK(hue_off(derived(0x7a8088, partner), 0x7a8088) < 8);
  CHECK(chroma(derived(0x7a8088, partner)) > 0.08);
}

TEST_CASE("a light theme is dark on light, a dark theme light on dark") {
  CHECK(lightness(derived(0x6d28d9, ground, light)) > 0.95);
  CHECK(lightness(derived(0x6d28d9, text, light)) < 0.25);
  CHECK(lightness(derived(0x6d28d9, ground, dark)) < 0.2);
  CHECK(lightness(derived(0x6d28d9, text, dark)) > 0.9);
}

TEST_CASE("the neutrals carry a trace of the brand's hue and those of a grey carry none") {
  CHECK(chroma(derived(0x6d28d9, text)) > 0.01);
  CHECK(hue_off(derived(0x6d28d9, text), 0x6d28d9) < 12);
  CHECK_EQ(chroma(derived(0x808080, text)), 0.0);
}

TEST_CASE("the accent moves only when the brand would not stand out or carries no text") {
  CHECK_EQ(derived(0x6d28d9, accent, dark).code, 0x6d28d9u);
  const hex moved = derived(0x20103a, accent, dark);
  CHECK(moved != hex(0x20103a));
  for (const theme::role& behind : {ground, surface, raised})
    CHECK(theme::difference(moved, derived(0x20103a, behind, dark)) >= 0.19);
  // Neither white nor black has 7 on this grey. (One of them has 4.5 on any color.)
  const auto strict = theme::derive(theme::from(0x808080).contrast(theme::level::high), light);
  CHECK(color(strict, accent) != hex(0x808080));
  CHECK(theme::contrast(color(strict, on_accent), color(strict, accent)) >= 7);
}

TEST_CASE(
    "hover and active go on from the fill, darker in a light theme and lighter in a dark one") {
  const auto day = theme::derive(theme::from(0x2a6f97), light);
  CHECK(lightness(color(day, accent_hover)) < lightness(color(day, accent)) - 0.03);
  CHECK(lightness(color(day, accent_active)) < lightness(color(day, accent_hover)) - 0.03);
  const auto night = theme::derive(theme::from(0x4a2c97), dark);
  CHECK(lightness(color(night, accent_hover)) > lightness(color(night, accent)) + 0.03);
}

TEST_CASE("hover turns the other way where the text on it would lose its contrast") {
  // White on this red is just readable, so it cannot become lighter.
  const auto night = theme::derive(theme::from(0xe11d2e), dark);
  CHECK(lightness(color(night, accent_hover)) < lightness(color(night, accent)));
  CHECK(theme::contrast(color(night, on_accent), color(night, accent_hover)) >= 4.5);
}

TEST_CASE("under the pointer and pressed a button goes the same way, and stays a color") {
  // A yellow, a pale pink, a pure green, a white and an almost black one; two middling ones.
  for (const unsigned seed :
       {0xffeb3b, 0xf8bbd0, 0x00ff00, 0xffffff, 0x1a1020, 0xe11d2e, 0x6d28d9, 0x0d9488})
    for (const theme::mode now : {light, dark}) {
      const auto colors = theme::derive(theme::from(hex(seed)), now);
      const double rest = lightness(color(colors, accent)),
                   hover = lightness(color(colors, accent_hover)),
                   pressed = lightness(color(colors, accent_active));
      CHECK((hover - rest) * (pressed - hover) > 0);
      CHECK((pressed < 0.94 || rest > pressed));
    }
}

TEST_CASE("a button of pure blue stays pure blue under the pointer and pressed") {
  for (const std::uint32_t blue : {0x0000ffu, 0x0010f8u}) {
    const auto day = theme::derive(theme::from(blue), light);
    CHECK_EQ(color(day, accent).code, blue);
    for (const auto& who : {accent_hover, accent_active}) {
      CHECK(hue_off(color(day, who), blue) < 0.5);
      CHECK(color(day, who).code >> 16 < 4); // hardly any red, and no more green than the brand
      CHECK((color(day, who).code >> 8 & 0xff) <= 0x10);
    }
    CHECK(theme::check(theme::from(blue), day).ok());
  }
}

TEST_CASE("the surfaces that were not given follow the one that was") {
  const auto with = [&](theme::mode now, const theme::role& who, unsigned value) {
    return theme::derive(look.with(now, who, value), now);
  };
  const auto usual = theme::derive(look, light);
  // A white page has white cards and menus, and a white card lies on the usual page.
  const auto white = with(light, ground, 0xffffff);
  CHECK_EQ(color(white, surface).code, 0xffffffu);
  CHECK_EQ(color(white, raised).code, 0xffffffu);
  CHECK(theme::contrast(color(white, border), hex(0xffffff)) > 1.2);
  CHECK_EQ(color(with(light, surface, 0xffffff), ground).code, color(usual, ground).code);
  CHECK_EQ(color(with(light, surface, 0xffffff), raised).code, 0xffffffu);
  // On a light grey one a card lies between the page and a white menu.
  const auto grey = with(light, ground, 0xf0f0f0);
  CHECK(std::fabs(lightness(color(grey, surface)) - 0.98) < 0.004);
  CHECK_EQ(color(grey, raised).code, 0xffffffu);
  // A dark page that is lighter than usual lifts what lies on it, a step each, in its own hue.
  const auto night = with(dark, ground, 0x282a36);
  const double page = lightness(hex(0x282a36));
  CHECK(std::fabs(lightness(color(night, surface)) - page - 0.04) < 0.005);
  CHECK(std::fabs(lightness(color(night, raised)) - page - 0.085) < 0.005);
  CHECK(hue_off(color(night, surface), hex(0x282a36)) < 8);
  // A black one leaves them where they are, with the brand's hue.
  const auto plain = theme::derive(look, dark), black = with(dark, ground, 0x000000);
  CHECK_EQ(color(black, surface).code, color(plain, surface).code);
  CHECK_EQ(color(black, raised).code, color(plain, raised).code);
  // From above: the page stays below a card that is darker than usual.
  const auto low = with(dark, surface, 0x080808);
  CHECK(lightness(color(low, ground)) < lightness(hex(0x080808)));
  // Between two it lies between them, and three given ones are as they were given.
  const auto two =
      theme::derive(look.with(dark, ground, 0x404040).with(dark, raised, 0x484848), dark);
  CHECK(lightness(color(two, surface)) > lightness(hex(0x404040)));
  CHECK(lightness(color(two, surface)) < lightness(hex(0x484848)));
  // On a page with little room for text of either kind, all three are one color.
  CHECK_EQ(color(with(dark, ground, 0x6b7280), raised).code, 0x6b7280u);
  // The text goes to the other end where only that is readable.
  CHECK(lightness(color(with(light, ground, 0x111827), text)) > 0.6);
}

TEST_CASE("the red of a failure turns away from a red brand") {
  const hex near_red = 0xd3202b;
  const double usual = theme::tone_of(derived(0x1e88e5, danger))[2];
  const double turned = theme::tone_of(derived(near_red.code, danger))[2];
  CHECK(std::fabs(usual - 26) < 3);
  CHECK(hue_off(derived(near_red.code, danger), near_red) > 8);
  CHECK(usual != turned);
}

TEST_CASE("level::high gives text a contrast of 7 and marks 4.5") {
  const auto high = theme::derive(theme::from(0x1e88e5).contrast(theme::level::high), light);
  for (const theme::role& behind : {ground, surface, raised}) {
    CHECK(theme::contrast(color(high, text_soft), color(high, behind)) >= 7);
    CHECK(theme::contrast(color(high, outline), color(high, behind)) >= 4.5);
  }
  CHECK(theme::contrast(derived(0x1e88e5, outline), derived(0x1e88e5, raised)) < 4.5);
}

TEST_CASE("an overridden role has the color given and the rules that read it follow") {
  const auto plain = theme::derive(look, light);
  const auto changed = theme::derive(look.with(danger, 0x7a0019), light);
  CHECK_EQ(color(changed, danger).code, 0x7a0019u);
  CHECK(color(changed, danger_tint) != color(plain, danger_tint));
  CHECK(color(changed, danger_hover) != color(plain, danger_hover));
  // What comes earlier, or from something else, stays.
  for (const theme::role& who : {brand, partner, ground, text, accent, success, warning, info})
    CHECK_EQ(color(changed, who).code, color(plain, who).code);
}

TEST_CASE("an override of a role that nothing reads changes that role alone") {
  CHECK_EQ(
      differing(theme::derive(look, dark), theme::derive(look.with(text_soft, 0xc0c0c0), dark)), 1);
}

TEST_CASE("an override for one mode leaves the other, and wins over one for both") {
  const auto one = look.with(dark, text_soft, 0xc0c0c0);
  CHECK_EQ(color(theme::derive(one, dark), text_soft).code, 0xc0c0c0u);
  CHECK_EQ(differing(theme::derive(one, light), theme::derive(look, light)), 0);
  for (const auto& both : {one.with(text_soft, 0x505050),
                           look.with(text_soft, 0x505050).with(dark, text_soft, 0xc0c0c0)}) {
    CHECK_EQ(color(theme::derive(both, dark), text_soft).code, 0xc0c0c0u);
    CHECK_EQ(color(theme::derive(both, light), text_soft).code, 0x505050u);
  }
}

TEST_CASE("the order of overrides does not matter") {
  const auto one = look.with(danger, 0x7a0019).with(accent, 0x0b6b4f).with(lane[2], 0x8a5a00);
  const auto other = look.with(lane[2], 0x8a5a00).with(accent, 0x0b6b4f).with(danger, 0x7a0019);
  for (const theme::mode shown : {light, dark})
    CHECK_EQ(differing(theme::derive(one, shown), theme::derive(other, shown)), 0);
}

TEST_CASE("instead takes the place of an override and keeps the others") {
  auto edited = look.with(danger, 0x7a0019);
  for (std::uint32_t value = 0x404040; value < 0x404100; ++value)
    edited = edited.instead(dark, text_soft, hex(value));
  CHECK_EQ(edited.replacements.count, 2);
  CHECK_EQ(edited.replacements.dropped, 0);
  CHECK_EQ(color(theme::derive(edited, dark), text_soft).code, 0x4040ffu);
  CHECK_EQ(color(theme::derive(edited, dark), danger).code, 0x7a0019u);
}

TEST_CASE("a set in the rule of another set gives each member its own") {
  const auto colors = theme::derive(look, light);
  for (int i = 0; i < lane.count; ++i)
    CHECK_EQ(color(colors, ended[i]).code,
             theme::mixed(color(colors, lane[i]), color(colors, track), 0.5).code);
  const auto changed = theme::derive(look.with(lane[2], 0x8a5a00), light);
  CHECK(color(changed, ended[2]) != color(colors, ended[2]));
  CHECK_EQ(color(changed, ended[1]).code, color(colors, ended[1]).code);
}

TEST_CASE("a set of categories is readable on its ground as one, with one lightness") {
  for (const theme::mode shown : {light, dark}) {
    const auto colors = theme::derive(look, shown);
    double least = 1, most = 0;
    for (const hex each : colors.all(lane)) {
      CHECK(theme::contrast(each, color(colors, track)) >= 3);
      least = std::fmin(least, lightness(each));
      most = std::fmax(most, lightness(each));
    }
    CHECK(most - least < 0.012);
  }
}

TEST_CASE("each builder of a rule makes the color it says") {
  const auto colors =
      theme::derive(theme::from(0x1e88e5)
                        .add(theme::role{"same"}, theme::fixed(0x112233))
                        .add(theme::role{"two"}, theme::fixed(0x112233, 0x445566))
                        .add(theme::role{"copy"}, theme::like(warning))
                        .add(theme::role{"ink"}, theme::ink_on(warning))
                        .add(theme::role{"pressed"}, theme::step(info, on_info, 0.05))
                        .add(theme::role{"plain"}, theme::like(warning).readable_on(surface))
                        .add(theme::role{"apart"}, theme::like(warning).apart_from(warning, 0.1)),
                    dark);
  CHECK_EQ(color(colors, theme::role{"same"}).code, 0x112233u);
  CHECK_EQ(color(colors, theme::role{"two"}).code, 0x445566u);
  CHECK_EQ(color(colors, theme::role{"copy"}).code, color(colors, warning).code);
  CHECK_EQ(color(colors, theme::role{"ink"}).code, theme::ink(color(colors, warning)).code);
  CHECK(color(colors, theme::role{"pressed"}) != color(colors, info));
  CHECK_EQ(color(colors, theme::role{"plain"}).code,
           theme::readable(color(colors, warning), color(colors, surface)).code);
  CHECK(theme::least_difference(color(colors, theme::role{"apart"}), color(colors, warning)) >=
        0.1);
}

TEST_CASE("one mode derived alone is the same as in both") {
  for (const auto& each : {theme::from(0x1e88e5).with(dark, danger, 0x7a0019), look}) {
    const auto both = theme::derive(each);
    for (const theme::mode shown : {light, dark}) {
      CHECK(both[shown].shown == shown);
      CHECK_EQ(differing(both[shown], theme::derive(each, shown)), 0);
    }
  }
}

TEST_CASE("what a rule asks adds up over its calls") {
  const theme::role pale{"pale"}, deep{"deep"}, badge{"badge"};
  const auto base = theme::from(0x1e88e5).add(pale, theme::fixed(0xb0b0b0));
  // Nothing darker than this is needed on white alone, and it has under 3 on the grey.
  const auto once =
      theme::derive(base.add(badge, theme::fixed(0x8a8a8a).readable_on(raised)), light);
  CHECK(theme::contrast(color(once, badge), color(once, pale)) < 3);
  for (const auto& rule : {theme::fixed(0x8a8a8a).readable_on(raised).readable_on(pale, 3.0),
                           theme::fixed(0x8a8a8a).readable_on(pale, 3.0).readable_on(raised)}) {
    const auto twice = theme::derive(base.add(badge, rule), light);
    CHECK(theme::contrast(color(twice, badge), color(twice, pale)) >= 3);
    CHECK(theme::contrast(color(twice, badge), color(twice, raised)) >= 4.5);
  }
  // Each ground with its own contrast: the first asks for less here, and is met sooner.
  const auto uneven = theme::derive(
      base.add(badge, theme::fixed(0x8a8a8a).readable_on(pale, 1.5).readable_on(raised)), light);
  CHECK(theme::contrast(color(uneven, badge), color(uneven, raised)) >= 4.5);
  CHECK(theme::contrast(color(uneven, badge), color(uneven, raised)) < 4.6);
  const auto all = theme::derive(base.add(deep, theme::fixed(0x404040))
                                     .add(badge, theme::fixed(0x484848)
                                                     .readable_on(raised, 3.0)
                                                     .seen_on(deep, 0.15)
                                                     .apart_from(pale, 0.1)),
                                 light);
  CHECK(theme::contrast(color(all, badge), color(all, raised)) >= 3);
  CHECK(theme::difference(color(all, badge), color(all, deep)) >= 0.15);
  CHECK(theme::least_difference(color(all, badge), color(all, pale)) >= 0.1);
}

TEST_CASE("a member of a set has one hue in the light and the dark theme") {
  double farthest = 0;
  for (unsigned i = 0; i < 150; ++i) {
    const int size = 2 + static_cast<int>(i % 7);
    const theme::role_set level{"level", size}, spread{"spread", size};
    const auto recipe =
        theme::from(seed_of(i))
            .add(track, theme::mix(surface, text, 0.08))
            .add(level, theme::categories().clear_of(danger).readable_on(track, theme::for_marks))
            .add(spread, theme::distinct().clear_of(danger).readable_on(track, theme::for_marks));
    const auto colors = theme::derive(recipe);
    for (const theme::role_set& set : {level, spread})
      for (int k = 0; k < size; ++k)
        farthest =
            std::fmax(farthest, hue_off(color(colors[light], set[k]), color(colors[dark], set[k])));
  }
  CHECK(farthest > 0);
  CHECK(farthest < 2); // degrees: the rounding to 8 bits
  // A program that wants another color at night says so.
  const auto other = theme::derive(look.with(dark, lane[2], 0xd0a040));
  CHECK_EQ(color(other[dark], lane[2]).code, 0xd0a040u);
  CHECK_EQ(color(other[light], lane[2]).code, color(theme::derive(look, light), lane[2]).code);
}

TEST_CASE("the colors of one brand are the ones this version of the library gives") {
  // A change here is a change of every theme in the field: say so in the CHANGELOG.
  const auto day = theme::derive(look, light), night = theme::derive(look, dark);
  const struct {
    theme::role who;
    std::uint32_t in_light, in_dark;
  } want[] = {
      {ground, 0xf6f5fa, 0x0e0d14}, {text_soft, 0x4b4955, 0xbab9c0}, {partner, 0xc79200, 0xc79200},
      {danger, 0xae0718, 0xd7272c}, {lane[0], 0x816dc3, 0xae9af5},   {lane[5], 0xaa6f00, 0xdc9c41},
  };
  for (const auto& each : want) {
    CHECK_EQ(color(day, each.who).css().view(), hex(each.in_light).css().view());
    CHECK_EQ(color(night, each.who).css().view(), hex(each.in_dark).css().view());
  }
  // Every color of the library's own roles, and of a set of each kind, in both modes, for three
  // kinds of brand.
  CHECK_EQ(theme::fingerprint(theme::from(0x6d28d9)), 0x7d9e8796u);
  CHECK_EQ(theme::fingerprint(theme::from(0x808080)), 3851963523u);
  CHECK_EQ(theme::fingerprint(theme::from(0xffd1dc).contrast(theme::level::high)), 4171520363u);
}

TEST_CASE("the fingerprint is that of the seeds, whatever a recipe adds or overrides") {
  const std::uint32_t seeds = theme::fingerprint(theme::from(0x6d28d9));
  CHECK_EQ(theme::fingerprint(look), seeds);
  CHECK_EQ(theme::fingerprint(look.with(danger, 0x7a0019)), seeds);
  CHECK(theme::fingerprint(theme::from(0x6d28da)) != seeds);
  CHECK(theme::fingerprint(look.partner(theme::harmony::triad)) != seeds);
  CHECK(theme::fingerprint(look.contrast(theme::level::high)) != seeds);
}

TEST_CASE("a color outside sRGB is given as its nearest, and one with no numbers is a color") {
  const theme::given_color strong = vtr::color::color<vtr::color::display_p3>{0.0f, 1.0f, 0.0f};
  CHECK(strong.widest == theme::gamut::p3);
  CHECK(hue_off(strong.value, 0x00ff00) < 6);
  const theme::given_color inside = vtr::color::color<vtr::color::oklch>{0.6f, 0.1f, 40.0f};
  CHECK(inside.widest == theme::gamut::srgb);
  const double no_number = std::numeric_limits<double>::quiet_NaN();
  const theme::given_color none = vtr::color::color<vtr::color::srgb, double>{no_number, 0, 0};
  CHECK(none.widest == theme::gamut::none);
  CHECK(none.value.code <= 0xffffffu);
}

TEST_CASE("more colors than a palette holds are dropped and the ones before them stay") {
  auto large = theme::from(0x6d28d9);
  for (const char* const name : {"a", "b", "c", "d"})
    large = large.add(theme::role_set{name, 50}, theme::mix(surface, text, 0.5));
  const auto colors = theme::derive(large, light);
  CHECK(colors.dropped);
  CHECK_EQ(colors.count, theme::palette::most);
  CHECK(colors.find(theme::role{"a", 49}).has_value());
  CHECK(!colors.find(theme::role{"d", 49}).has_value());
  CHECK_EQ(theme::derive(
               theme::from(0x6d28d9).add(theme::role_set{"all", 1000}, theme::categories()), light)
               .count,
           theme::palette::most);
}

TEST_CASE("a palette finds a role, the members of a set, and nothing for a stranger") {
  const auto colors = theme::derive(look, light);
  CHECK_EQ(colors.all(lane).size(), std::size_t{6});
  CHECK_EQ(colors.all(lane[2]).size(), std::size_t{1});
  CHECK_EQ(colors.all(lane[2])[0].code, color(colors, lane[2]).code);
  CHECK_EQ(colors.all(accent).size(), std::size_t{1});
  CHECK(colors.all(note).empty());
  CHECK(!colors.find(lane).has_value());
  CHECK(!colors.find(lane[6]).has_value());
}

TEST_CASE("a brand color of any kind gives a theme without a finding") {
  int themes = 0, with_findings = 0;
  for (const theme::level aim : {theme::level::standard, theme::level::high})
    for (unsigned i = 0; i < 400; ++i)
      for (const theme::mode shown : {light, dark}) {
        const auto recipe = theme::from(seed_of(i)).contrast(aim);
        const auto found = theme::check(recipe, theme::derive(recipe, shown));
        ++themes;
        if (!found.ok()) {
          ++with_findings;
          const auto words = theme::describe(found.items[0]);
          std::printf("  %s: %.*s\n", seed_of(i).css().c_str(), static_cast<int>(words.size()),
                      words.data());
        }
      }
  CHECK_EQ(themes, 1600);
  CHECK_EQ(with_findings, 0);
}

TEST_CASE("each harmony gives a theme without a finding") {
  int with_findings = 0;
  for (const theme::harmony where : {theme::harmony::analogous, theme::harmony::triad,
                                     theme::harmony::split_complement, theme::harmony::complement})
    for (unsigned i = 0; i < 150; ++i)
      for (const theme::mode shown : {light, dark}) {
        const auto recipe = theme::from(seed_of(i)).partner(where);
        with_findings += !theme::check(recipe, theme::derive(recipe, shown)).ok();
      }
  CHECK_EQ(with_findings, 0);
}

TEST_CASE("sets of two to eight are readable and distinct whatever the brand color") {
  // Of the sets for marks at the usual contrast, none falls short of what it should have; text
  // and level::high leave less room, but no theme is refused for it.
  int with_findings = 0, short_marks = 0, near_danger = 0;
  double least = 1;
  for (const theme::level aim : {theme::level::standard, theme::level::high})
    for (const theme::ratio& needed : {theme::for_marks, theme::for_text})
      for (unsigned i = 0; i < 24; ++i)
        for (int size = 2; size <= 8; size += 2)
          for (const theme::few_roles& avoided :
               {theme::few_roles(danger), theme::few_roles{success, warning, danger, info}}) {
            const theme::role_set level{"level", size}, spread{"spread", size};
            const auto recipe =
                theme::from(seed_of(i * 7))
                    .contrast(aim)
                    .add(track, theme::mix(surface, text, 0.08).carries(text))
                    .add(level, theme::categories().clear_of(avoided).readable_on(track, needed))
                    .add(spread, theme::distinct().clear_of(avoided).readable_on(track, needed));
            const auto colors = theme::derive(recipe);
            for (const theme::mode shown : {light, dark}) {
              with_findings += !theme::check(recipe, colors[shown]).ok();
              for (const theme::role_set& set : {level, spread}) {
                if (set.name == level.name && size > 4)
                  continue; // hue alone cannot do that for every vision
                const auto all = colors[shown].all(set);
                if (avoided.count == 1 && aim == theme::level::standard && needed.high < 5)
                  for (const hex each : all)
                    near_danger +=
                        theme::least_difference(each, color(colors[shown], danger)) < 0.05;
                for (std::size_t a = 0; a < all.size(); ++a)
                  for (std::size_t b = 0; b < a; ++b) {
                    const double apart = theme::least_difference(all[a], all[b]);
                    least = std::fmin(least, apart);
                    short_marks += aim == theme::level::standard && needed.high < 5 && size < 8 &&
                                   apart < 0.03;
                  }
              }
            }
          }
  CHECK_EQ(with_findings, 0);
  CHECK_EQ(short_marks, 0);
  CHECK_EQ(near_danger, 0);
  CHECK(least > 0.01);
}

TEST_CASE("a background softens until each text it carries is readable on it") {
  const auto strong = theme::mix(surface, text, 0.45);
  for (const theme::mode shown : {light, dark}) {
    const auto plain = theme::derive(theme::from(0x1e88e5).add(track, strong), shown);
    CHECK(theme::contrast(color(plain, text_soft), color(plain, track)) < 4.5);
    const auto colors =
        theme::derive(theme::from(0x1e88e5).add(track, strong.carries({text, text_soft})), shown);
    CHECK(theme::contrast(color(colors, text_soft), color(colors, track)) >= 4.5);
    CHECK(theme::contrast(color(colors, text), color(colors, track)) >= 4.5);
    // No further than it takes.
    CHECK(theme::contrast(color(colors, text_soft), color(colors, track)) < 4.6);
  }
}

TEST_CASE("a rule meets every color of a set that it names") {
  const theme::role badge{"badge"}, fill{"fill"};
  const auto lanes = theme::from(0x1e88e5).add(lane, theme::distinct());
  for (const theme::mode shown : {light, dark}) {
    const auto colors = theme::derive(
        lanes.add(badge, theme::fixed(0xb0a030).clear_of(lane))
            .add(note, theme::fixed(0x808080).readable_on(lane, 2.0).seen_on(lane, 0.1))
            .add(fill, theme::like(lane[3]).seen_on(lane, 0.1)),
        shown);
    CHECK(color(colors, fill) != color(colors, lane[3]));
    for (const hex each : colors.all(lane)) {
      CHECK(theme::least_difference(color(colors, badge), each) >= 0.05);
      CHECK(theme::contrast(color(colors, note), each) >= 2);
      CHECK(theme::difference(color(colors, note), each) >= 0.1);
      CHECK(theme::difference(color(colors, fill), each) >= 0.1);
    }
  }
}

// The colors of a hex in a type of its own, which no hex becomes unasked.
struct wrapped {
  hex inside{};

  wrapped() = default;
  explicit wrapped(hex value) : inside(value) {}

  static wrapped fitted(theme::tone wanted) { return wrapped(hex::fitted(wanted)); }
  template <class Space>
  auto as() const {
    return inside.as<Space>();
  }
  auto css() const { return inside.css(); }
  friend theme::tone tone_of(const wrapped& value) { return theme::tone_of(value.inside); }
  friend double luminance(const wrapped& value) { return theme::luminance(value.inside); }
  template <class Line>
  friend Line& add_given(Line& out, const wrapped& value) {
    return out.add_code(value.inside.code);
  }
  bool operator==(const wrapped&) const = default;
};

TEST_CASE("the rules and the checks are the same for another type of color") {
  const theme::recipe recipes[] = {
      look.require(theme::apart(accent, danger, 0.3)),
      theme::from(0xfff9c4)
          .contrast(theme::level::high)
          .partner(hex(0xff1744))
          .with(light, ground, 0xe0f0e0)
          .with(text_soft, 0x8a8f98)
          .with(success, 0x204010)
          .with(track, theme::given_color(vtr::color::color<vtr::color::rec2020>{-1, 1, 0}))
          .add(track, theme::fixed(0x808080).seen_on(ground, 0.1))
          .add(note, theme::step(accent, on_accent, {-0.1, 0.1}).clear_of(warning))
          .add(lane, theme::distinct().clear_of(danger))};
  int found = 0, said = 0;
  for (const theme::recipe& from : recipes) {
    const auto plain = theme::derive(from);
    for (const theme::mode shown : {light, dark}) {
      using work = theme::detail::derivation<wrapped>;
      auto other = theme::detail::nothing_yet<wrapped>(from, shown);
      work way(from, other);
      auto before = plain; // of a set: the theme up to it
      for (int part = 0; part < work::parts(from); ++part) {
        const theme::addition* const set = work::set_of(from, part);
        if (set == nullptr) {
          way.run(part);
          continue;
        }
        before.in_light.count = before.in_dark.count = other.count;
        way.take(*set, theme::detail::place_sets(*set, before.in_light, before.in_dark));
      }
      REQUIRE(other.count == plain[shown].count);
      for (int i = 0; i < other.count; ++i)
        CHECK_EQ(other.value[i].inside.code, plain[shown].value[i].code);
      const auto same = [](const auto& one, const auto& another) {
        REQUIRE(one.count == another.count);
        for (int i = 0; i < one.count; ++i)
          CHECK_EQ(theme::describe(one.items[i]).view(), theme::describe(another.items[i]).view());
        return one.count;
      };
      found += same(theme::check(from, other), theme::check(from, plain[shown]));
      said += same(theme::remarks(from, other), theme::remarks(from, plain[shown]));
    }
  }
  CHECK(found >= 4);
  CHECK(said >= 4);
}

TEST_CASE("black and nearly black buttons change under the pointer") {
  for (const std::uint32_t seed : {0x000000u, 0x050505u, 0x0a0014u, 0x100000u}) {
    const auto colors = theme::derive(theme::from(hex(seed)), light);
    const hex rest = color(colors, accent), hover = color(colors, accent_hover),
              pressed = color(colors, accent_active);
    CHECK_EQ(rest.code, seed);
    CHECK(theme::difference(rest, hover) > 0.03);
    CHECK(theme::difference(hover, pressed) > 0.03);
  }
}
