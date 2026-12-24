// What people can see of colors: contrast.hpp against WCAG's own numbers, vision.hpp against
// the published matrices, and gamut_edge.hpp against the gamut test it searches.
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>

#include <vtr/color/contrast.hpp>
#include <vtr/color/format.hpp>
#include <vtr/color/gamut.hpp>
#include <vtr/color/gamut_edge.hpp>
#include <vtr/color/vision.hpp>
#include <vtr/testing/testing.hpp>

namespace c = vtr::color;

namespace {
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

c::color<c::srgb, double> hex(std::uint32_t code) {
  return c::decode<c::b8g8r8x8, c::srgb, double>(code);
}
double between(std::uint32_t one, std::uint32_t other) { return c::contrast(hex(one), hex(other)); }
bool near(double got, double want, double tolerance) { return std::fabs(got - want) <= tolerance; }
} // namespace

TEST_CASE("black on white has a contrast of 21 and a color on itself of 1") {
  CHECK(near(between(0x000000, 0xffffff), 21.0, 1e-6));
  CHECK_EQ(between(0x6d28d9, 0x6d28d9), 1.0);
}

TEST_CASE("the contrast on white agrees with the ratios everyone quotes") {
  // #767676 is the lightest grey that passes 4.5 on white and #949494 the lightest that
  // passes 3; the next grey of each fails.
  CHECK(near(between(0x767676, 0xffffff), 4.54, 0.005));
  CHECK(near(between(0x777777, 0xffffff), 4.48, 0.005));
  CHECK(near(between(0x949494, 0xffffff), 3.03, 0.005));
  CHECK(between(0x959595, 0xffffff) < 3.0);
  CHECK(near(between(0xff0000, 0xffffff), 4.00, 0.005));
  CHECK(near(between(0x0000ff, 0xffffff), 8.59, 0.005));
  CHECK(near(between(0x00ff00, 0xffffff), 1.37, 0.005));
}

TEST_CASE("the contrast of two colors does not depend on their order or their spaces") {
  const auto dark = hex(0x6d28d9), light = hex(0xffb300);
  const double ratio = c::contrast(dark, light);
  CHECK(near(c::contrast(light, dark), ratio, 1e-12));
  CHECK(
      near(c::contrast(c::convert<c::oklch>(dark), c::convert<c::display_p3>(light)), ratio, 1e-9));
  constexpr double known = c::contrast(c::color<c::srgb>{0, 0, 0}, c::color<c::srgb>{1, 1, 1});
  CHECK(near(known, 21, 1e-6));
}

TEST_CASE("the luminance of the sRGB primaries is WCAG's 0.2126, 0.7152 and 0.0722") {
  CHECK(near(c::luminance(hex(0xff0000)), 0.2126, 5e-5));
  CHECK(near(c::luminance(hex(0x00ff00)), 0.7152, 5e-5));
  CHECK(near(c::luminance(hex(0x0000ff)), 0.0722, 5e-5));
}

TEST_CASE("the dichromats' matrices are the published ones") {
  // Machado, Oliveira and Fernandes, the rows for severity 1.0, as on the authors' page.
  constexpr double want[3][9] = {
      {0.152286, 1.052583, -0.204868, 0.114503, 0.786281, 0.099216, -0.003882, -0.048116, 1.051998},
      {0.367322, 0.860646, -0.227968, 0.280085, 0.672501, 0.047413, -0.011820, 0.042940, 0.968881},
      {1.255528, -0.076749, -0.178779, -0.078411, 0.930809, 0.147602, 0.004733, 0.691367,
       0.303900}};
  constexpr c::vision who[3] = {c::vision::protan, c::vision::deutan, c::vision::tritan};
  for (int v = 0; v < 3; ++v)
    for (int i = 0; i < 9; ++i)
      CHECK_EQ(c::vision_matrix(who[v]).m[i / 3][i % 3], want[v][i]);
}

TEST_CASE("every vision sees white and black as they are, at every severity") {
  for (const c::vision who : {c::vision::protan, c::vision::deutan, c::vision::tritan})
    for (int step = 0; step <= 40; ++step) {
      const c::mat3 m = c::vision_matrix(who, step / 40.0);
      for (int row = 0; row < 3; ++row)
        CHECK(near(m.m[row][0] + m.m[row][1] + m.m[row][2], 1.0, 2.1e-6));
    }
}

TEST_CASE("the matrices change smoothly with the severity") {
  // A mistyped digit in one step of the table breaks the run of its element.
  for (const c::vision who : {c::vision::protan, c::vision::deutan, c::vision::tritan})
    for (int step = 1; step < 10; ++step)
      for (int i = 0; i < 9; ++i) {
        const auto at = [&](int k) { return c::vision_matrix(who, k / 10.0).m[i / 3][i % 3]; };
        CHECK(std::fabs(at(step - 1) - 2 * at(step) + at(step + 1)) < 0.085);
      }
}

TEST_CASE("a severity between two published ones is their mean, and others are held to 0 to 1") {
  const c::mat3 half = c::vision_matrix(c::vision::deutan, 0.45);
  const c::mat3 low = c::vision_matrix(c::vision::deutan, 0.4);
  const c::mat3 high = c::vision_matrix(c::vision::deutan, 0.5);
  CHECK(near(half.m[0][0], (low.m[0][0] + high.m[0][0]) / 2, 1e-12));
  CHECK(near(c::vision_matrix(c::vision::protan, 0.05).m[0][0], (1 + 0.856167) / 2, 1e-12));
  for (const double none : {0.0, -1.0, -infinity, no_number})
    CHECK_EQ(c::vision_matrix(c::vision::protan, none).m[0][0], 1.0);
  for (const double all : {1.0, 2.0, infinity})
    CHECK_EQ(c::vision_matrix(c::vision::protan, all).m[0][0], 0.152286);
}

TEST_CASE("a red and a green that differ plainly nearly meet for deutan vision") {
  const auto red = hex(0xc05a4a), green = hex(0x7f7f2f);
  const auto apart = [&](c::vision who) {
    return c::delta_e_ok(c::convert<c::oklab>(c::simulate(red, who)),
                         c::convert<c::oklab>(c::simulate(green, who)));
  };
  CHECK(apart(c::vision::normal) > 0.12);
  CHECK(apart(c::vision::deutan) < apart(c::vision::normal) / 2);
}

TEST_CASE("normal vision leaves a color untouched and the others keep its space") {
  const c::color<c::srgb> given{0.1f, 0.2f, 0.3f};
  const auto same = c::simulate(given, c::vision::normal);
  for (std::size_t i = 0; i < 3; ++i)
    CHECK_EQ(same[i], given[i]);
  const auto in_p3 = c::simulate(c::convert<c::display_p3>(given), c::vision::tritan);
  const auto in_srgb = c::simulate(given, c::vision::tritan);
  for (std::size_t i = 0; i < 3; ++i)
    CHECK(near(double{c::convert<c::srgb>(in_p3)[i]}, double{in_srgb[i]}, 1e-5));
}

TEST_CASE("the strongest chroma is inside the gamut and a little more is outside") {
  int looked_at = 0;
  for (double lightness = 0.05; lightness < 1; lightness += 0.05)
    for (double hue = 0; hue < 360; hue += 7.5) {
      const double most = c::max_chroma<c::srgb>(lightness, hue);
      const auto fits = [&](double chroma, double slack) {
        const auto shown = c::convert<c::srgb>(c::color<c::oklch, double>{lightness, chroma, hue});
        return shown[0] >= -slack && shown[1] >= -slack && shown[2] >= -slack &&
               shown[0] <= 1 + slack && shown[1] <= 1 + slack && shown[2] <= 1 + slack;
      };
      CHECK(most > 0);
      CHECK(fits(most, 1e-4));
      CHECK(!fits(most + 1e-3, 1e-6));
      ++looked_at;
    }
  CHECK(looked_at >= 19 * 48);
}

TEST_CASE("the strongest chroma at a corner of the gamut is the corner's own") {
  for (const std::uint32_t code : {0xff0000u, 0x00ff00u, 0xffff00u, 0x00ffffu, 0xff00ffu}) {
    const auto corner = c::convert<c::oklch>(hex(code));
    CHECK(near(c::max_chroma<c::srgb>(corner[0], corner[2]), corner[1], 2e-5));
  }
  CHECK(near(c::max_chroma<c::srgb>(0.7, 145), 0.220, 5e-4));
}

TEST_CASE("at the hue of pure blue the edge is where the gamut bends in, before the blue") {
  const auto blue = c::convert<c::oklch>(hex(0x0000ff));
  const double most = c::max_chroma<c::srgb>(blue[0], blue[2]);
  CHECK(near(blue[1], 0.313, 5e-4));
  CHECK(near(most, 0.266, 5e-4));
}

TEST_CASE("everything on the way to the strongest chroma is in the gamut, around pure blue too") {
  for (double hue = 262; hue < 266; hue += 0.25)
    for (double lightness = 0.40; lightness < 0.50; lightness += 0.0025) {
      const double most = c::max_chroma<c::srgb>(lightness, hue);
      double least_red = 0;
      for (int i = 1; i <= 50; ++i) {
        const c::color<c::oklch, double> at{lightness, most * i / 50, hue};
        least_red = std::fmin(least_red, c::convert<c::srgb_linear>(at)[0]);
      }
      CHECK(least_red > -1e-5);
    }
}

TEST_CASE("a chroma that is enough is returned as it is, and one out of reach changes nothing") {
  int enough = 0, short_of_it = 0;
  for (double lightness = 0.1; lightness < 1; lightness += 0.1)
    for (double hue = 0; hue < 360; hue += 15) {
      const double most = c::max_chroma<c::srgb>(lightness, hue);
      for (const double wanted : {0.01, 0.04, 0.05, 0.13, 0.2}) {
        const double got = c::max_chroma<c::srgb>(lightness, hue, wanted);
        if (wanted < most) {
          CHECK_EQ(got, wanted);
          ++enough;
        } else {
          CHECK(near(got, most, 2e-5));
          CHECK(got <= wanted);
          ++short_of_it;
        }
      }
    }
  CHECK(enough > 100);
  CHECK(short_of_it > 100);
  for (const double none : {0.0, -0.1, no_number})
    CHECK_EQ(c::max_chroma<c::srgb>(0.7, 145, none), 0.0);
}

TEST_CASE("a wider space shows a stronger green") {
  CHECK(c::max_chroma<c::display_p3>(0.8, 165) > c::max_chroma<c::srgb>(0.8, 165) + 0.05);
  CHECK(c::max_chroma<c::rec2020>(0.8, 165) > c::max_chroma<c::display_p3>(0.8, 165) + 0.1);
}

TEST_CASE("a lightness no screen shows has no chroma") {
  for (const double lightness : {-0.1, 1.1, no_number, infinity, -infinity})
    CHECK_EQ(c::max_chroma<c::srgb>(lightness, 30), 0.0);
  CHECK(c::max_chroma<c::srgb>(1.0, 30) < 1e-3);
  CHECK_EQ(c::max_chroma<c::srgb>(0.5, no_number), 0.0);
}
