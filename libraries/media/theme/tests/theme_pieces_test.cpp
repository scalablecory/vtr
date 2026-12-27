// The pieces that need no theme: hex.hpp, harmony.hpp, categories.hpp and terminal.hpp.
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

#include <vtr/color/difference.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/theme/categories.hpp>
#include <vtr/theme/harmony.hpp>
#include <vtr/theme/hex.hpp>
#include <vtr/theme/terminal.hpp>

namespace theme = vtr::theme;
using theme::hex;

namespace {
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

double lightness(hex value) { return theme::tone_of(value)[0]; }
double chroma(hex value) { return theme::tone_of(value)[1]; }
double hue(hex value) { return theme::tone_of(value)[2]; }
// How far `to` is round the wheel from `from`, 0 to 360.
double turn(hex from, hex to) { return std::fmod(hue(to) - hue(from) + 720, 360); }
bool near(double got, double want, double tolerance) { return std::fabs(got - want) <= tolerance; }

// The least difference of two of a set, as `who` sees them.
double least_between(std::span<const hex> set, theme::vision who) {
  double least = 2;
  for (std::size_t i = 0; i < set.size(); ++i)
    for (std::size_t k = 0; k < i; ++k)
      least = std::fmin(least, theme::difference(set[i], set[k], who));
  return least;
}
} // namespace

TEST_CASE("a hex color is its 24 bits, in a pixel, in a style sheet and in any space") {
  const hex violet = 0x6d28d9;
  CHECK_EQ(violet.code, 0x6d28d9u);
  CHECK_EQ(violet.css().view(), "#6d28d9");
  CHECK_EQ(violet.pixel<vtr::color::b8g8r8x8>(), 0x6d28d9u);
  CHECK_EQ(violet.pixel<vtr::color::r5g6b5>(), std::uint16_t{13 << 11 | 10 << 5 | 26});
  CHECK(near(violet.as<vtr::color::srgb>()[0], 0x6d / 255.0, 1e-6));
}

TEST_CASE("at run time a number above 0xffffff loses its upper bits") {
  volatile std::uint32_t code = 0xff123456;
  CHECK_EQ(hex(std::uint32_t{code}).code, 0x123456u);
}

TEST_CASE("a grey has no chroma and no hue, so that rounding does not tint what follows it") {
  for (std::uint32_t level = 0; level < 256; ++level) {
    const theme::tone grey = theme::tone_of(level * 0x010101);
    CHECK_EQ(grey[1], 0.0);
    CHECK_EQ(grey[2], 0.0);
  }
  CHECK(chroma(0x808081) > 0);
}

TEST_CASE("a color that is fitted keeps its lightness and hue and gives up chroma") {
  const hex shown = theme::fitted({0.6, 0.35, 150});
  CHECK(near(lightness(shown), 0.6, 0.02));
  CHECK(near(hue(shown), 150, 3));
  CHECK(chroma(shown) < 0.25);
}

TEST_CASE("the tone of a color of 24 bits gives that color back") {
  static_assert(theme::fitted(theme::tone_of(0x0000ff)) == hex(0x0000ff));
  int changed = 0;
  const auto look_at = [&](std::uint32_t red, std::uint32_t green, std::uint32_t blue) {
    const hex value{red << 16 | green << 8 | blue};
    changed += theme::fitted(theme::tone_of(value)) == value ? 0 : 1;
  };
  // The twelve edges of the cube, with its corners.
  for (std::uint32_t at = 0; at < 256; ++at)
    for (const std::uint32_t one : {0u, 255u})
      for (const std::uint32_t other : {0u, 255u}) {
        look_at(at, one, other);
        look_at(one, at, other);
        look_at(one, other, at);
      }
  CHECK_EQ(changed, 0);
  for (std::uint32_t red = 0; red < 256; red += 15)
    for (std::uint32_t green = 0; green < 256; green += 15)
      for (std::uint32_t blue = 0; blue < 256; blue += 15)
        look_at(red, green, blue);
  CHECK_EQ(changed, 0);
  // Beside pure blue, where the way out from grey leaves the gamut and comes back.
  for (std::uint32_t red = 0; red < 4; ++red)
    for (std::uint32_t green = 0; green < 40; green += 2)
      for (std::uint32_t blue = 1; blue < 256; blue += 2)
        look_at(red, green, blue);
  CHECK_EQ(changed, 0);
}

TEST_CASE("a blue with the digits of a style sheet, or stronger than any, is still that blue") {
  CHECK_EQ(theme::fitted({0.452, 0.313, 264.05}).css().view(), "#0000ff");
  CHECK_EQ(theme::fitted({0.452, 0.4, 264.05}).css().view(), "#0000ff");
  // In the gap itself: as near as an eye can tell, and not the end before the gap.
  const theme::tone between{0.452, 0.29, 264.05};
  const auto shown = theme::fitted(between).as<vtr::color::oklab>();
  CHECK(vtr::color::delta_e_ok(shown, vtr::color::convert<vtr::color::oklab>(between)) < 0.004);
  // Half a degree on there is no way behind the gap, and the chroma is cut before it.
  CHECK(near(chroma(theme::fitted({0.452, 0.313, 263.5})), 0.241, 0.004));
}

TEST_CASE("more chroma asked for beside blue gives no less") {
  for (const double hue : {263.4, 263.8, 264.0, 264.05, 264.2, 265.0})
    for (const double light : {0.3, 0.4, 0.452, 0.5}) {
      double last = 0;
      for (int i = 20; i <= 50; ++i) {
        const double now = theme::detail::cut_to_srgb({light, i * 0.01, hue})[1];
        CHECK(now > last - 0.002);
        last = now;
      }
    }
}

// The way over the gap at every hue, tenth by tenth, and how many of them it leads on from.
template <class Gamut>
int gaps_found(bool where_none_is_said) {
  int out = 0;
  for (int h = 0; h < 3600; ++h)
    for (int l = 1; l < 50; ++l) {
      const theme::tone wanted{l * 0.02, 0.6, h * 0.1};
      auto cut = wanted;
      cut[1] = vtr::color::max_chroma<Gamut>(wanted[0], wanted[2], wanted[1]);
      if (theme::detail::has_no_gap(wanted[2]) == where_none_is_said)
        out += theme::detail::over_the_gap<Gamut>(wanted, cut)[1] != cut[1];
    }
  return out;
}

TEST_CASE("where no gap is said to be beside the gamut, none is found") {
  CHECK_EQ(gaps_found<vtr::color::srgb>(true), 0);
  CHECK_EQ(gaps_found<vtr::color::display_p3>(true), 0);
  CHECK_EQ(gaps_found<vtr::color::rec2020>(true), 0);
  CHECK(gaps_found<vtr::color::srgb>(false) > 0);
  CHECK(gaps_found<vtr::color::rec2020>(false) > 0);
}

TEST_CASE("most hues are not asked for a gap, and blue is, a turn on too") {
  for (const double hue : {0.0, 29.0, 142.0, 235.0, 271.0, 359.0, 264.0 + 360 - 30})
    CHECK(theme::detail::has_no_gap(hue));
  for (const double hue : {242.0, 264.0, 264.0 + 360, 264.0 - 360, no_number})
    CHECK(!theme::detail::has_no_gap(hue));
}

TEST_CASE("a color given with numbers that are none, or endless, is still a color") {
  for (const double bad : {no_number, infinity, -infinity, 1e300})
    for (int at = 0; at < 3; ++at) {
      theme::tone value{0.6, 0.1, 40};
      value[static_cast<std::size_t>(at)] = bad;
      CHECK(theme::fitted(value).code <= 0xffffffu);
    }
}

TEST_CASE("the difference of two colors is Oklab's, and black and white are 1 apart") {
  CHECK(near(theme::difference(0x000000, 0xffffff), 1.0, 1e-6));
  CHECK_EQ(theme::difference(0x6d28d9, 0x6d28d9), 0.0);
  const double want = vtr::color::delta_e_ok(hex(0x118844).as<vtr::color::oklab>(),
                                             hex(0xbb5522).as<vtr::color::oklab>());
  CHECK(near(theme::difference(0x118844, 0xbb5522), want, 1e-6));
}

TEST_CASE("the least difference is that of the vision that tells the two apart worst") {
  const hex red = 0xc05a4a, olive = 0x7f7f2f;
  double least = 2;
  for (const theme::vision who :
       {theme::vision::normal, theme::vision::protan, theme::vision::deutan, theme::vision::tritan})
    least = std::fmin(least, theme::difference(red, olive, who));
  CHECK(near(theme::least_difference(red, olive), least, 1e-12));
  CHECK(least < theme::difference(red, olive) / 2);
}

TEST_CASE("the harmonies are the turns that their names say") {
  // A color soft enough that no turn of it is cut by the gamut.
  const hex seed = theme::fitted({0.65, 0.08, 40});
  CHECK(near(turn(seed, theme::complement(seed)), 180, 2));
  CHECK(near(turn(seed, theme::analogous(seed)[0]), 30, 2));
  CHECK(near(turn(seed, theme::analogous(seed)[1]), 330, 2));
  CHECK(near(turn(seed, theme::analogous(seed, 15)[0]), 15, 2));
  CHECK(near(turn(seed, theme::split_complement(seed)[0]), 150, 2));
  CHECK(near(turn(seed, theme::split_complement(seed)[1]), 210, 2));
  CHECK(near(turn(seed, theme::triad(seed)[0]), 120, 2));
  CHECK(near(turn(seed, theme::triad(seed)[1]), 240, 2));
  for (int i = 0; i < 3; ++i)
    CHECK(near(turn(seed, theme::square(seed)[static_cast<std::size_t>(i)]), 90 * (i + 1), 2));
  CHECK(near(lightness(theme::complement(seed)), 0.65, 0.01));
  CHECK(near(chroma(theme::complement(seed)), 0.08, 0.005));
}

TEST_CASE("a grey stays as it is however far it is turned") {
  CHECK_EQ(theme::turned(0x808080, 90).code, 0x808080u);
  CHECK_EQ(theme::complement(0xffffff).code, 0xffffffu);
}

TEST_CASE("a mix runs from the first color to the second in Oklab") {
  CHECK_EQ(theme::mixed(0x6d28d9, 0xffb300, 0).code, 0x6d28d9u);
  CHECK_EQ(theme::mixed(0x6d28d9, 0xffb300, 1).code, 0xffb300u);
  CHECK(near(lightness(theme::mixed(0x000000, 0xffffff, 0.25)), 0.25, 0.003));
}

TEST_CASE("a ramp falls in even steps of lightness and keeps the hue") {
  const auto steps = theme::ramp<7>(0x1e88e5);
  for (std::size_t i = 0; i < steps.size(); ++i) {
    CHECK(near(lightness(steps[i]), 0.96 - 0.12 * static_cast<double>(i), 0.012));
    if (i > 0 && i < 6)
      CHECK(near(hue(steps[i]), hue(0x1e88e5), 8));
  }
}

TEST_CASE("a yellow turns towards amber as it darkens and a blue keeps its hue") {
  const theme::tone yellow = theme::tone_of(0xffee00), blue = theme::tone_of(0x1e88e5);
  CHECK(theme::shaded(yellow, 0.5)[2] < yellow[2] - 20);
  CHECK(theme::shaded(yellow, 0.5)[2] >= 72);
  CHECK_EQ(theme::shaded(yellow, 0.99)[2], yellow[2]);
  CHECK_EQ(theme::shaded(blue, 0.3)[2], blue[2]);
}

TEST_CASE("a pastel gains chroma as it darkens and a strong color does not") {
  const theme::tone pastel = theme::tone_of(0xffd1dc), strong = theme::tone_of(0xe11d2e);
  CHECK(theme::shaded(pastel, 0.6)[1] > pastel[1] * 2);
  CHECK(theme::shaded(pastel, 0.3)[1] <= 0.16);
  CHECK_EQ(theme::shaded(strong, 0.3)[1], strong[1]);
}

TEST_CASE("a readable shade has the contrast on every ground and is the nearest to have it") {
  const std::array<hex, 2> grounds{0xffffff, 0xe6e6e9};
  for (const hex like : {hex(0xffb300), hex(0x1e88e5), hex(0xffd1dc), hex(0x6d28d9)}) {
    const hex found = theme::readable(like, grounds, 4.5);
    for (const hex ground : grounds)
      CHECK(theme::contrast(found, ground) >= 4.5);
    if (found.code == like.code)
      continue;
    // A shade a little closer to the start fails.
    const theme::tone from = theme::tone_of(like);
    const double back = lightness(found) + (from[0] > lightness(found) ? 0.02 : -0.02);
    CHECK(theme::contrast(theme::fitted(theme::shaded(from, back)), grounds[1]) < 4.5);
  }
}

TEST_CASE("a color that is readable already comes back untouched") {
  CHECK_EQ(theme::readable(0x6d28d9, 0xffffff).code, 0x6d28d9u);
}

TEST_CASE("on a middling ground the text goes whichever way is nearer") {
  // 3 to 1 on this blue can be had darker and lighter.
  const hex ground = 0x4a7fc0;
  CHECK(lightness(theme::readable(theme::fitted({0.80, 0.05, 250}), ground, 3)) >
        lightness(ground));
  CHECK(lightness(theme::readable(theme::fitted({0.40, 0.05, 250}), ground, 3)) <
        lightness(ground));
}

TEST_CASE(
    "when no shade has the contrast the result is white or black, whichever is closer to it") {
  CHECK_EQ(theme::readable(0x808080, 0x808080, 10).code, 0x000000u);
  CHECK_EQ(theme::readable(0x404040, 0x606060, 10).code, 0xffffffu);
}

TEST_CASE("the ink for a fill is white where white is readable, and else nearly black in its hue") {
  CHECK_EQ(theme::ink(0x6d28d9).code, 0xffffffu);
  // Black has a little more here, and white is readable.
  CHECK(theme::contrast(0x000000, 0x767676) > theme::contrast(0xffffff, 0x767676));
  CHECK_EQ(theme::ink(0x767676).code, 0xffffffu);
  const hex on_amber = theme::ink(0xffb300);
  CHECK(theme::contrast(on_amber, 0xffb300) >= 4.5);
  CHECK(lightness(on_amber) < 0.25);
  CHECK(chroma(on_amber) > 0);
  // No text has 7 on these greys: the better of black and white, which meet between them.
  CHECK_EQ(theme::ink(0x707070, 7).code, 0xffffffu);
  CHECK_EQ(theme::ink(0x7c7c7c, 7).code, 0x000000u);
}

TEST_CASE("a set of categories has one lightness") {
  const auto set = theme::categories<8>();
  for (const hex each : set)
    CHECK(near(lightness(each), 0.7, 0.006));
}

TEST_CASE("up to four categories can be told apart by everyone") {
  const auto check = [](std::span<const hex> set) {
    for (const theme::vision who : {theme::vision::normal, theme::vision::protan,
                                    theme::vision::deutan, theme::vision::tritan})
      CHECK(least_between(set, who) >= 0.03);
  };
  check(theme::categories<2>());
  check(theme::categories<3>());
  check(theme::categories<4>());
}

TEST_CASE("eight categories can be told apart by normal vision, and no two hues crowd") {
  const auto set = theme::categories<8>();
  CHECK(least_between(set, theme::vision::normal) >= 0.03);
  for (std::size_t i = 0; i < set.size(); ++i)
    for (std::size_t k = 0; k < i; ++k) {
      const double off = turn(set[i], set[k]);
      CHECK(std::fmin(off, 360 - off) >= 18);
    }
}

TEST_CASE("eight distinct colors can be told apart by everyone, and level ones cannot") {
  const auto worst = [](std::span<const hex> set) {
    double least = 2;
    for (std::size_t i = 0; i < set.size(); ++i)
      for (std::size_t k = 0; k < i; ++k)
        least = std::fmin(least, theme::least_difference(set[i], set[k]));
    return least;
  };
  CHECK(worst(theme::distinct<8>()) >= 0.03);
  CHECK(worst(theme::categories<8>()) < worst(theme::distinct<8>()));
  // So less is asked of more than six, unless the program says how much.
  CHECK_EQ(theme::category_options{}.least_between(6), 0.03);
  CHECK_EQ(theme::category_options{}.least_between(7), 0.02);
  CHECK_EQ(theme::category_options{.least_apart = 0.04}.least_between(7), 0.04);
}

TEST_CASE("the first category has the hue asked for, or the next that is allowed") {
  CHECK(near(hue(theme::categories<5>({.first_hue = 300})[0]), 300, 2));
  const hex red = 0xd0202a;
  const auto kept_off = theme::categories<6>({.first_hue = hue(red)}, std::span(&red, 1));
  for (const hex each : kept_off) {
    const double off = turn(red, each);
    CHECK(std::fmin(off, 360 - off) >= 16); // 18, less what rounding to 8 bits turns a hue
  }
}

TEST_CASE("a set with numbers that are none is still a set") {
  for (const double bad : {no_number, infinity, -infinity}) {
    CHECK(theme::categories<4>({.lightness = bad})[3].code <= 0xffffffu);
    CHECK(theme::categories<4>({.chroma = bad})[3].code <= 0xffffffu);
    CHECK(theme::categories<4>({.first_hue = bad})[3].code <= 0xffffffu);
    CHECK(theme::categories<4>({.stagger = bad})[3].code <= 0xffffffu);
  }
}

TEST_CASE("the colors of a terminal find themselves among the 256") {
  // xterm's cube has 0, 95, 135, 175, 215, 255; its greys are 8, 18, ... 238.
  CHECK_EQ(theme::terminal256(0x000000), 16);
  CHECK_EQ(theme::terminal256(0xffffff), 231);
  CHECK_EQ(theme::terminal256(0x5f87af), 67);
  CHECK_EQ(theme::terminal256(0xff0000), 196);
  CHECK_EQ(theme::terminal256(0x080808), 232);
  CHECK_EQ(theme::terminal256(0xeeeeee), 255);
}

TEST_CASE("the nearest color of a table is the nearest to the eye, the first of equals") {
  CHECK_EQ(theme::nearest(0xf01010, theme::xterm16), 9);
  CHECK_EQ(theme::nearest(0x00c0c8, theme::xterm16), 6);
  const std::array<hex, 3> twice{0x112233, 0x445566, 0x445566};
  CHECK_EQ(theme::nearest(0x445566, twice), 1);
  CHECK_EQ(theme::nearest(0x445566, {}), 0);
}
