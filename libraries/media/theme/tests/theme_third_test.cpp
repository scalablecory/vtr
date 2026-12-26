// A third color (recipe::third): where it comes from, that a theme which does not ask for one is
// the same without it, how it keeps apart from the others, and what is said when it cannot.
#include <cmath>
#include <cstdint>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/check.hpp>
#include <vtr/theme/css.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/repair.hpp>
#include <vtr/theme/unrounded.hpp>
#include <vtr/theme/wide.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;
using theme::dark, theme::gamut, theme::hex, theme::light;
using kind = theme::finding::kind;

namespace {
constexpr theme::role tag{"tag"};
constexpr theme::role_set lane{"lane", 4};
constexpr auto look = theme::from(0x6d28d9)
                          .partner(theme::harmony::triad)
                          .third()
                          .add(tag, theme::mix(surface, third, 0.3).carries(text))
                          .add(lane, theme::categories().clear_of({danger, third}));
constexpr theme::checked<look> colors;
constexpr auto wide_look = theme::from(theme::p3(0x00c26e)).third();
constexpr theme::checked<wide_look> wide_colors;

constexpr theme::harmony with_two[] = {theme::harmony::analogous, theme::harmony::triad,
                                       theme::harmony::split_complement};
constexpr theme::role family[] = {other_partner, third,      on_third,  third_hover,
                                  third_active,  third_tint, third_text};

template <class Color>
Color color(const theme::basic_palette<Color>& from, const theme::role& who) {
  const auto found = from.find(who);
  REQUIRE(found.has_value());
  return *found;
}
double hue(hex value) { return theme::tone_of(value)[2]; }
double lightness(hex value) { return theme::tone_of(value)[0]; }
double off(double one, double other) {
  const double between = std::fabs(std::fmod(one - other + 720, 360));
  return between > 180 ? 360 - between : between;
}
int count(const theme::report& in, kind what, const theme::role& first) {
  int out = 0;
  for (const theme::finding& each : in)
    out += each.what == what && each.first == first;
  return out;
}
bool says(const theme::finding& each, std::string_view words) {
  return theme::describe(each).view().find(words) != std::string_view::npos;
}
// The cube of brand colors, then scattered ones.
hex seed_of(unsigned i) {
  if (i < 125)
    return (i % 5 * 255 / 4) << 16 | (i / 5 % 5 * 255 / 4) << 8 | (i / 25 * 255 / 4);
  std::uint32_t mixed = i * 2654435761u;
  mixed = (mixed ^ mixed >> 15) * 2246822519u;
  return mixed >> 8;
}
// The least distance of the third color from the three others, to every vision.
template <class Color>
double least_apart(const theme::basic_palette<Color>& in) {
  double out = 2;
  for (const theme::role& other : {accent, second, danger})
    for (const theme::vision who : {theme::vision::normal, theme::vision::protan,
                                    theme::vision::deutan, theme::vision::tritan})
      out = std::fmin(out, theme::difference(color(in, third), color(in, other), who));
  return out;
}
} // namespace

TEST_CASE("the third color is the other partner of the harmony") {
  const hex seed = 0x1e88e5;
  const double turns[] = {330, 240, 210};
  for (int i = 0; i < 3; ++i) {
    const auto asked = theme::from(seed).partner(with_two[i]).third();
    const hex found = color(theme::derive(asked, light), other_partner);
    CHECK(off(hue(found), hue(seed) + turns[i]) < 4);
    CHECK_EQ(theme::degrees_of_other(with_two[i]), turns[i]);
    CHECK_EQ(color(theme::derive(asked, dark), other_partner).code, found.code);
  }
}

TEST_CASE("the other partner is had alone, whether or not the theme asks for it") {
  for (const hex seed : {hex(0x6d28d9), hex(0xdc2626), hex(0x808080), hex(0xffd000)})
    for (const theme::harmony where : with_two) {
      const auto plain = theme::from(seed).partner(where);
      const auto alone = theme::other_partner_of(plain);
      REQUIRE(alone.has_value());
      CHECK_EQ(alone->code, color(theme::derive(plain.third(), dark), other_partner).code);
      CHECK_EQ(theme::widest_other_partner_of(plain)->value.code, alone->code);
    }
  CHECK(!theme::other_partner_of(theme::from(0x6d28d9).partner(theme::harmony::complement)));
  CHECK(!theme::widest_other_partner_of(theme::from(0x6d28d9).partner(theme::harmony::complement)));
  CHECK_EQ(theme::other_partner_of(theme::from(0x6d28d9).third(0x123456))->code, 0x123456u);
}

TEST_CASE("a third color changes no other, and a theme that does not ask has none") {
  for (unsigned i = 0; i < 200; ++i)
    for (int which = 0; which < 4; ++which) {
      const auto without = theme::from(seed_of(i)).partner(static_cast<theme::harmony>(which));
      const auto with = which < 3 ? without.third() : without.third(seed_of(i + 500));
      for (const theme::mode shown : {light, dark}) {
        const auto before = theme::derive(without, shown), after = theme::derive(with, shown);
        CHECK_EQ(before.count, 42);
        REQUIRE(after.count == 49);
        int changed = 0;
        for (int at = 0; at < before.count; ++at)
          changed += before.value[at] != after.value[at] || before.who[at] != after.who[at];
        CHECK_EQ(changed, 0);
        for (const theme::role& each : family) {
          CHECK(!before.find(each));
          CHECK(after.find(each).has_value());
        }
      }
    }
}

TEST_CASE("a third color of the program's own is used as it is, beside any harmony") {
  for (const theme::harmony where : {theme::harmony::triad, theme::harmony::complement}) {
    const auto asked = theme::from(0x6d28d9).partner(where).third(0x0ea5e9);
    for (const theme::mode shown : {light, dark}) {
      const auto now = theme::derive(asked, shown);
      CHECK_EQ(color(now, other_partner).code, 0x0ea5e9u);
      CHECK_EQ(color(now, third).code, 0x0ea5e9u);
      CHECK(theme::check(asked, now).ok());
    }
  }
  // Also when it is nearly the brand color: it is said and not moved.
  const auto same = theme::from(0x6d28d9).third(0x6d30d9);
  const auto now = theme::derive(same, light);
  CHECK_EQ(color(now, third).code, 0x6d30d9u);
  CHECK_EQ(count(theme::remarks(same, now), kind::close, third), 1);
}

TEST_CASE("beside a given second color the third lies in the middle of the wider arc") {
  for (const hex other : {hex(0xffb300), hex(0x00c26e), hex(0x1e88e5), hex(0xe11d2e)}) {
    const hex seed = 0x6d28d9;
    const auto found = theme::other_partner_of(theme::from(seed).partner(other));
    REQUIRE(found.has_value());
    const double from_seed = off(hue(*found), hue(seed)), from_other = off(hue(*found), hue(other));
    // As far from the one as from the other, unless that is the red of danger.
    if (off(hue(*found), 26) > 35)
      CHECK(std::fabs(from_seed - from_other) < 5);
    CHECK(from_seed > 80 && from_other > 80);
  }
  // Beside a grey, across from the one that has a hue.
  CHECK(off(hue(*theme::other_partner_of(theme::from(0x808080).partner(0x1e88e5))),
            hue(0x1e88e5) + 180) < 4);
  CHECK(off(hue(*theme::other_partner_of(theme::from(0x1e88e5).partner(0x808080))),
            hue(0x1e88e5) + 180) < 4);
}

TEST_CASE("the third color keeps clear of danger's red and of the second color, which moves too") {
  for (int turn = 0; turn < 360; turn += 3) {
    const hex seed = theme::turned(0x3f7fbf, turn);
    for (const theme::harmony where : with_two) {
      const auto now = theme::derive(theme::from(seed).partner(where).third(), light);
      const double here = hue(color(now, other_partner));
      CHECK(off(here, 26) > 28); // 32, less what rounding to 8 bits turns
      CHECK(off(here, hue(color(now, partner))) > 28);
      CHECK(off(here, hue(seed)) > 24);
    }
  }
}

TEST_CASE("a grey brand has two partners with a hue, the second one quieter") {
  for (const std::uint32_t seed :
       {0x808080u, 0x7a8088u, 0x000000u, 0x0a0a0au, 0xffffffu, 0xf4f1ecu})
    for (const theme::harmony where : with_two) {
      const auto asked = theme::from(seed).partner(where).third();
      for (const theme::mode shown : {light, dark}) {
        const auto now = theme::derive(asked, shown);
        CHECK(theme::check(asked, now).ok());
        const double one = theme::tone_of(color(now, partner))[1];
        const double other = theme::tone_of(color(now, other_partner))[1];
        CHECK(other > 0.05 && other < 0.09);
        CHECK(one > other + 0.01);
      }
    }
  // As far from one another as the two partners of a brand with a hue; that of the triad is moved
  // 16 degrees back, clear of danger's red.
  const double apart[] = {60, 104, 60};
  for (int i = 0; i < 3; ++i) {
    const auto now = theme::derive(theme::from(0x808080).partner(with_two[i]).third(), light);
    CHECK(std::fabs(off(hue(color(now, partner)), hue(color(now, other_partner))) - apart[i]) < 4);
  }
}

TEST_CASE("a third color of any brand gives a theme without a finding, told apart by everyone") {
  int themes = 0, close = 0;
  for (unsigned i = 0; i < 700; ++i)
    for (const theme::harmony where : with_two) {
      auto asked = theme::from(seed_of(i)).partner(where).third();
      if (i % 4 == 3)
        asked = asked.contrast(theme::level::high);
      for (const theme::mode shown : {light, dark}) {
        const auto now = theme::derive(asked, shown);
        CHECK(theme::check(asked, now).ok());
        const auto said = theme::remarks(asked, now);
        CHECK_EQ(count(said, kind::alike, third), 0);
        CHECK(least_apart(now) >= 0.05);
        if (where == theme::harmony::triad) {
          ++themes;
          close += count(said, kind::close, third) > 0;
        }
        // It is still that color, and not black: a step aside is a quarter of the way at most,
        // beside what it takes to be seen on the surfaces.
        const double seen =
            lightness(color(theme::derive(asked.third(color(now, other_partner)), shown), third));
        CHECK(std::fabs(lightness(color(now, third)) - seen) < 0.26);
      }
    }
  CHECK(close * 100 < themes * 4); // brands without much color
}

TEST_CASE("a third color that a color-blind person takes for another moves a little") {
  // The green across from this violet is the amber of `second` to deutan vision.
  const auto asked = theme::from(0x6d28d9).third();
  const auto now = theme::derive(asked, light);
  const hex start = color(now, other_partner), end = color(now, third);
  CHECK(theme::least_difference(start, color(now, second)) < 0.05);
  CHECK(end != start);
  CHECK(theme::difference(start, end) < 0.08);
  CHECK(off(hue(start), hue(end)) < 3);
  CHECK(theme::remarks(asked, now).ok());
}

TEST_CASE("a complement has no third color to find, and the check says what has") {
  const auto asked = theme::from(0x6d28d9).partner(theme::harmony::complement).third();
  CHECK(!asked.has_third());
  const auto now = theme::derive(asked, light);
  CHECK_EQ(now.count, 42);
  const auto found = theme::check(asked, now);
  REQUIRE(found.count == 1);
  CHECK(found.items[0].what == kind::no_third);
  CHECK(says(found.items[0], ".third(0x...) gives one"));
  CHECK(says(found.items[0], "harmony::triad"));
}

TEST_CASE("a role of a third color that was not asked for is unknown, with the way to it") {
  const auto asked = theme::from(0x6d28d9).with(third_hover, 0x123456);
  const auto found = theme::check(asked, theme::derive(asked, light));
  REQUIRE(found.count == 1);
  CHECK(found.items[0].what == kind::unknown_role);
  CHECK(says(found.items[0], "no role \"third-hover\""));
  CHECK(says(found.items[0], ".third() gives"));
  CHECK(!says(found.items[0], ".add("));
}

TEST_CASE("the names of the third color are free in a theme that does not ask for it") {
  const auto own = theme::from(0x6d28d9).add(third, theme::fixed(0x6d28d9).decorative());
  const auto now = theme::derive(own, light);
  CHECK(theme::check(own, now).ok());
  CHECK_EQ(count(theme::remarks(own, now), kind::close, third), 0);
  const auto both = own.third();
  const auto twice = theme::check(both, theme::derive(both, light));
  REQUIRE(twice.count == 1);
  CHECK(twice.items[0].what == kind::given_twice);
}

TEST_CASE("a third color that is near another to somebody is a remark, until it is exempted") {
  const struct {
    std::uint32_t given;
    theme::role other;
    kind what;
  } cases[] = {{0x6d30d9, accent, kind::close},
               {0xc79210, second, kind::close},
               {0xb00a1c, danger, kind::close},
               {0x7f9f20, second, kind::alike}};
  for (const auto& each : cases) {
    const auto asked = theme::from(0x6d28d9).third(each.given);
    const auto now = theme::derive(asked, light);
    CHECK(theme::check(asked, now).ok());
    int named = 0;
    for (const theme::finding& said : theme::remarks(asked, now))
      if (said.first == third && said.second == each.other) {
        CHECK(said.what == each.what);
        ++named;
      }
    CHECK_EQ(named, 1);
    const auto left = asked.exempt(third, each.other);
    for (const theme::finding& said : theme::remarks(left, now))
      CHECK(!(said.first == third && said.second == each.other));
  }
}

TEST_CASE("a given third color that would be lost moves until it is seen, and it is said") {
  const auto asked = theme::from(0x6d28d9).third(0xf4f4ff);
  const auto now = theme::derive(asked, light);
  CHECK_EQ(color(now, other_partner).code, 0xf4f4ffu);
  CHECK(color(now, third) != hex(0xf4f4ff));
  CHECK_EQ(count(theme::remarks(asked, now), kind::faint, third), 1);
  // One that is seen, with less contrast than a mark needs, stays and wants an outline.
  const auto pale = theme::from(0x6d28d9).third(0xffd000);
  CHECK_EQ(count(theme::remarks(pale, theme::derive(pale, light)), kind::blends, third), 1);
}

TEST_CASE("what a third color must hold is checked of an override") {
  const auto base = theme::from(0x6d28d9).partner(theme::harmony::triad).third();
  const auto finding_of = [&](const theme::role& who, std::uint32_t value) {
    const auto asked = base.with(who, value);
    const auto found = theme::check(asked, theme::derive(asked, light));
    REQUIRE(found.count > 0);
    return found.items[0];
  };
  for (const theme::role& who : {on_third, third_text}) {
    const auto found = finding_of(who, 0xd0e8e0);
    CHECK(found.what == kind::contrast);
    CHECK(found.first == who);
  }
  // The text follows a tint, as far as it still can be read on the page: a middling grey is out.
  CHECK(finding_of(third_tint, 0x707070).what == kind::contrast);
  for (const theme::role& who : {third, third_hover, third_active}) {
    const auto found = finding_of(who, 0xfbfbfd);
    CHECK(found.what == kind::unseen);
    CHECK(found.first == who);
  }
  // Text that its own tint carries is lost on the page.
  const auto dark_tint = base.with(third_tint, 0x202020).with(third_text, 0xf0f0f0);
  const auto lost = theme::check(dark_tint, theme::derive(dark_tint, light));
  CHECK(count(lost, kind::contrast, third_text) > 0);
  // An override is used as it is given, also where a found color would have moved, and the rules
  // that read it follow.
  for (const std::uint32_t value : {0x0ea5e9u, 0x6d28d9u}) {
    const auto own = theme::derive(base.with(third, value), light);
    CHECK_EQ(color(own, third).code, value);
    CHECK(off(hue(color(own, third_text)), hue(value)) < 4);
  }
}

TEST_CASE("a button in the third color that looks the same when pressed is a remark") {
  const auto asked = theme::from(0x6d28d9).third(0x0ea5e9).with(third_active, 0x0ea5e9);
  const auto said = theme::remarks(asked, theme::derive(asked, light));
  CHECK_EQ(count(said, kind::still, third_active), 1);
}

TEST_CASE("a remark on the third color has a way out") {
  const auto asked = theme::from(0x6d28d9).third(0x6d30d9);
  const auto said = theme::remarks(asked, theme::derive(asked, light));
  const theme::finding* close = nullptr;
  for (const theme::finding& each : said)
    if (each.what == kind::close)
      close = &each;
  REQUIRE(close != nullptr);
  const auto better = theme::repair(asked, light, third, *close);
  REQUIRE(better.has_value());
  const auto mended = asked.instead(light, third, better->value);
  CHECK_EQ(count(theme::remarks(mended, theme::derive(mended, light)), kind::close, third), 0);
}

TEST_CASE("the fingerprint covers the third color of a theme that has one") {
  const auto plain = theme::from(0x6d28d9);
  CHECK_EQ(theme::fingerprint(plain), 0x7d9e8796u); // as before there was a third color
  const std::uint32_t found = theme::fingerprint(plain.third());
  CHECK(found != 0x7d9e8796u);
  CHECK(theme::fingerprint(plain.third(0x0ea5e9)) != theme::fingerprint(plain.third(0x0ea5ea)));
  CHECK_EQ(theme::fingerprint(plain.third().with(third, 0x123456)), found);
  const auto wide = theme::from(theme::p3(0x00c26e));
  CHECK(theme::fingerprint(wide) != theme::fingerprint(wide.third()));
}

TEST_CASE("the compiler derives a third color as the running program does") {
  volatile std::uint32_t hidden = 0x6d28d9;
  theme::recipe asked = look;
  asked.seed = hex(std::uint32_t{hidden});
  const auto now = theme::derive(asked);
  for (const theme::mode shown : {light, dark}) {
    const auto& made = shown == light ? colors.in_light.colors : colors.in_dark.colors;
    REQUIRE(made.count == now[shown].count);
    int differing = 0;
    for (int i = 0; i < made.count; ++i)
      differing += made.value[i] != now[shown].value[i];
    CHECK_EQ(differing, 0);
  }
  CHECK_EQ(colors[third][light].code, 0x00c29du);
  constexpr std::string_view sheet = theme::css_sheet<colors, second, third, third_text>;
  CHECK(sheet.find("--third:#00c29d;--third-text:#") != std::string_view::npos);
}

TEST_CASE("each screen has a third color of its own, in one hue and told apart") {
  int themes_beyond_srgb = 0, themes_beyond_p3 = 0, stronger = 0;
  for (int turn = 0; turn < 360; turn += 24)
    for (const auto& seed : {theme::p3(theme::turned(0x00c26e, turn).code),
                             theme::rec2020(theme::turned(0xe01010, turn).code)})
      for (const theme::harmony where : with_two) {
        const auto asked = theme::from(seed).partner(where).third();
        for (const theme::mode shown : {light, dark}) {
          const theme::wide_palette now = theme::derive_wide(asked, shown);
          CHECK(theme::check(asked, now.srgb).ok());
          if (now.widest < gamut::p3)
            continue;
          ++themes_beyond_srgb;
          CHECK(theme::check(asked, now.p3).ok());
          CHECK(least_apart(now.p3) >= 0.05);
          const theme::tone narrow = theme::tone_of(color(now.srgb, other_partner));
          const theme::tone wide = theme::tone_of(color(now.p3, other_partner));
          CHECK(off(narrow[2], wide[2]) < 1);
          CHECK(wide[1] > narrow[1] - 0.002);
          stronger += wide[1] > narrow[1] + 0.01;
          const auto alone = theme::widest_other_partner_of(asked);
          REQUIRE(alone.has_value());
          if (now.widest == gamut::p3) {
            CHECK(alone->in<theme::p3_shade>() == color(now.p3, other_partner));
            continue;
          }
          CHECK(theme::check(asked, now.rec2020).ok());
          CHECK(least_apart(now.rec2020) >= 0.05);
          CHECK(alone->in<theme::rec2020_shade>() == color(now.rec2020, other_partner));
          ++themes_beyond_p3;
        }
      }
  CHECK(themes_beyond_srgb > 100);
  CHECK(themes_beyond_p3 > 20);
  CHECK(stronger > 50);
}

TEST_CASE("the compiler checks a wide theme with a third color, given beyond sRGB or found") {
  const auto now = theme::derive_wide(wide_look, dark);
  CHECK(theme::on<vtr::color::display_p3, wide_colors>[third][dark] == color(now.p3, third));
  // A third color alone can ask for more than sRGB.
  const auto asked = theme::from(0x6d28d9).third(theme::p3(0x00c26e));
  CHECK(asked.widest() == gamut::p3);
  const auto all = theme::derive_wide(asked, light);
  CHECK(color(all.p3, third) == theme::given_color(theme::p3(0x00c26e)).in<theme::p3_shade>());
  const auto none = theme::from(0x6d28d9).third(theme::oklch(0.7, 0.4, 150));
  const auto found = theme::check(none, theme::derive(none, light));
  REQUIRE(found.count == 1);
  CHECK(found.items[0].what == kind::outside);
  CHECK(found.items[0].first == other_partner);
}

TEST_CASE("the unrounded third color rounds to that of the plain theme") {
  for (const std::uint32_t seed : {0x6d28d9u, 0x1e88e5u, 0x808080u}) {
    const auto asked = theme::from(seed).partner(theme::harmony::triad).third();
    const auto plain = theme::derive(asked);
    const auto exact = theme::derive_unrounded(asked);
    for (const theme::mode shown : {light, dark}) {
      REQUIRE(exact[shown].count == 49);
      for (const theme::role& each : family)
        CHECK_EQ(color(exact[shown], each).rounded().code, color(plain[shown], each).code);
    }
  }
}
