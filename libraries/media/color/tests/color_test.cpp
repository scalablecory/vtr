// color against an independent high-precision reference (tests/reference.py, mpmath at
// 60 digits), published values (IEC 61966-2-1, BT.2020, Ottosson's Oklab table, CSS
// Color 4, Sharma's CIEDE2000 data) and invariants (round trips, white points, plans).
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <span>
#include <type_traits>

#include <vtr/color/color.hpp>
#include <vtr/testing/testing.hpp>

namespace c = vtr::color;

namespace {
struct rng {
  std::uint64_t s;
  std::uint64_t next() noexcept {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  double uniform(double lo = 0, double hi = 1) noexcept {
    return lo + (hi - lo) * static_cast<double>(next() >> 11) * 0x1p-53;
  }
};

bool near(double got, double want, double tol) {
  const bool ok = std::fabs(got - want) <= tol * std::fmax(1.0, std::fabs(want));
  if (!ok)
    std::printf("  got %.17g want %.17g (tolerance %g)\n", got, want, tol);
  return ok;
}

template <class S, class T>
bool near(const c::color<S, T>& got, std::array<double, 3> want, double tol) {
  bool ok = true;
  for (int i = 0; i < 3; ++i)
    ok = near(got[static_cast<std::size_t>(i)], want[static_cast<std::size_t>(i)], tol) && ok;
  return ok;
}

using cd = c::color<c::srgb, double>;

// tests/reference.py output: sRGB inputs and their coordinates in other spaces.
struct vector_row {
  std::array<double, 3> srgb, xyz, lab65, lch65, oklab, oklch, p3, lab50;
};
const vector_row vectors[] = {
    {{1, 0, 0},
     {0.41239079926595948, 0.21263900587151036, 0.019330818715591851},
     {53.23711559542936, 80.090113523103829, 67.203263511722133},
     {53.23711559542936, 104.55001152926585, 39.99986515439813},
     {0.62795536061455156, 0.2248630610659742, 0.12584629853073511},
     {0.62795536061455156, 0.25768330773615691, 29.233885192342613},
     {0.91748755732516575, 0.20028680774084711, 0.13856059121111409},
     {54.290541404671914, 80.804928170435254, 69.890964768624269}},
    {{0, 1, 0},
     {0.35758433938387796, 0.71516867876775593, 0.11919477979462599},
     {87.735519109660011, -86.18159689039895, 83.186620273629995},
     {87.735519109660011, 119.78013789910384, 136.01306868501491},
     {0.86643961153566946, -0.23388757418790786, 0.17949847989672997},
     {0.86643961153566946, 0.29482724033701648, 142.4953388878099},
     {0.45840159019103024, 0.98526458332505445, 0.29829470783345858},
     {87.8185343650279, -79.271060775551501, 80.994581484399103}},
    {{0, 0, 1},
     {0.18048078840183429, 0.072192315360733715, 0.95053215224966058},
     {32.300872903980177, 79.195270307404208, -107.85546553974265},
     {32.300872903980177, 133.80841634911248, 306.28880325729326},
     {0.45201371838534288, -0.032456984168763766, -0.31152814767837511},
     {0.45201371838534288, 0.3132143716646011, 264.05202063805506},
     {0, 0, 0.95958802667580965},
     {29.568301979096678, 68.287364602546847, -112.0297095251052}},
    {{0.9, 0.6, 0.2},
     {0.4446036969649932, 0.39763915461377018, 0.084657582311989691},
     {69.301048575936127, 20.458864436231937, 61.714591667608629},
     {69.301048575936127, 65.017351212732316, 71.659241903691428},
     {0.74287887720828589, 0.051235127983216388, 0.13437275241257455},
     {0.74287887720828589, 0.14380916149671279, 69.128598676149679},
     {0.85655939668134342, 0.61314894482765932, 0.28633779523957662},
     {69.863910389646361, 23.60592592637871, 62.073000362891736}},
    {{0.02, 0.01, 0.03},
     {0.001334216952880263, 0.001050327892099828, 0.002329297890073368},
     {0.94875729483047057, 1.3761146966911524, -1.6952248016957717},
     {0.94875729483047057, 2.1834556983675788, 309.06829041145135},
     {0.10372526875361445, 0.01255472028140174, -0.015049354932452552},
     {0.10372526875361445, 0.019598573550826962, 309.83609508912273},
     {0.018224619687143622, 0.010331941988509616, 0.02838122487950953},
     {0.93946506073637656, 1.221187730266612, -1.6925028974332405}},
    {{1.2, -0.1, 0.5}, // outside the gamut: conversion keeps it outside
     {0.66057611119433073, 0.33082291919564423, 0.23158002695483904},
     {64.227486431769304, 97.08637982810752, 18.948250347940874},
     {64.227486431769304, 98.918154751166907, 11.043536237397403},
     {0.73047758113375695, 0.29522381366334173, 0.047209721740623303},
     {0.73047758113375695, 0.29897467782532119, 9.0853400993472023},
     {1.1011575732293929, 0.22280445813000154, 0.5064658138304581},
     {65.22176430287313, 96.733026019450486, 21.222703167494218}},
};

template <class D>
std::array<double, 9> npm_of() {
  const c::mat3 m = c::rgb_to_xyz_matrix<D>();
  return {m.m[0][0], m.m[0][1], m.m[0][2], m.m[1][0], m.m[1][1],
          m.m[1][2], m.m[2][0], m.m[2][1], m.m[2][2]};
}
} // namespace

TEST_CASE("color: a value is its three coordinates and nothing else") {
  static_assert(sizeof(c::color<c::srgb, float>) == 12);
  static_assert(sizeof(c::color<c::lab<c::d50>, double>) == 24);
  static_assert(std::is_trivially_copyable_v<c::color<c::oklch, float>>);
  static_assert(std::is_standard_layout_v<c::color<c::oklch, float>>);
  // Distinct spaces are distinct types: no implicit conversion between them.
  static_assert(!std::is_convertible_v<c::color<c::srgb>, c::color<c::srgb_linear>>);
  static_assert(!std::is_convertible_v<c::color<c::lab<c::d50>>, c::color<c::lab<c::d65>>>);
  constexpr c::color<c::srgb> x{0.25f, 0.5f, 0.75f};
  CHECK(x[1] == 0.5f);
  CHECK(c::color_cast<double>(x)[2] == 0.75);
}

TEST_CASE("color: primary matrices equal the reference and the published tables") {
  const std::array<double, 9> srgb = npm_of<c::srgb_definition>();
  const std::array<double, 9> want_srgb = {
      0.41239079926595948,  0.35758433938387796, 0.18048078840183429,
      0.21263900587151036,  0.71516867876775593, 0.072192315360733715,
      0.019330818715591851, 0.11919477979462599, 0.95053215224966058};
  const std::array<double, 9> want_p3 = {0.48657094864821629,
                                         0.26566769316909295,
                                         0.1982172852343625,
                                         0.22897456406974884,
                                         0.69173852183650616,
                                         0.079286914093745001,
                                         0,
                                         0.045113381858902576,
                                         1.0439443689009758};
  const std::array<double, 9> want_2020 = {0.63695804830129129,
                                           0.14461690358620837,
                                           0.16888097516417206,
                                           0.26270021201126703,
                                           0.67799807151887102,
                                           0.059301716469861946,
                                           0,
                                           0.028072693049087508,
                                           1.0609850577107909};
  const std::array<double, 9> p3 = npm_of<c::display_p3_definition>();
  const std::array<double, 9> r2020 = npm_of<c::rec2020_definition>();
  for (std::size_t i = 0; i < 9; ++i) {
    CHECK(near(srgb[i], want_srgb[i], 1e-15));
    CHECK(near(p3[i], want_p3[i], 1e-15));
    CHECK(near(r2020[i], want_2020[i], 1e-15));
  }
  // IEC 61966-2-1 prints the sRGB matrix to four places.
  const double iec[9] = {0.4124, 0.3576, 0.1805, 0.2126, 0.7152, 0.0722, 0.0193, 0.1192, 0.9505};
  for (std::size_t i = 0; i < 9; ++i)
    CHECK(std::fabs(srgb[i] - iec[i]) <= 0.5e-4 + 1e-12);
  // The Y rows are the luma coefficients of BT.709 and BT.2020.
  CHECK(std::fabs(r2020[3] - 0.2627) < 0.5e-4 && std::fabs(r2020[4] - 0.6780) < 0.5e-4 &&
        std::fabs(r2020[5] - 0.0593) < 0.5e-4);
  // White maps to white.
  const auto w = c::convert<c::xyz<c::d65>>(c::color<c::srgb_linear, double>{1, 1, 1});
  CHECK(near(w, {0.3127 / 0.3290, 1, (1 - 0.3127 - 0.3290) / 0.3290}, 1e-15));
}

TEST_CASE("color: transfer functions invert each other and match their definitions") {
  CHECK(near(c::srgb_transfer::to_linear(0.5), 0.21404114048223244, 1e-15));
  CHECK(c::srgb_transfer::to_linear(0.04045) == 0.04045 / 12.92);
  CHECK(near(c::bt709_transfer::from_linear(0.0179999), 4.5 * 0.0179999,
             1e-15)); // the linear segment
  // BT.709's printed constants leave a step at beta: 0.081 below, 1.099 * 0.018^0.45 -
  // 0.099 = 0.0812 at it. Codes in that step decode to below beta, so they do not round
  // trip (README, known hazards). BT.2020's exact constants close it.
  CHECK(near(c::bt709_transfer::from_linear(0.018), 1.099 * std::pow(0.018, 0.45) - 0.099, 1e-15));
  CHECK(std::fabs(c::bt2020_transfer::from_linear(0.018053968510807) - 4.5 * 0.018053968510807) <
        1e-12);
  CHECK(near(c::bt709_transfer::from_linear(1.0), 1.0, 1e-15));
  CHECK(near(c::bt2020_transfer::from_linear(1.0), 1.0, 1e-14));
  CHECK(near(c::gamma_transfer<563.0 / 256>::to_linear(0.5), std::pow(0.5, 563.0 / 256), 1e-15));
  // Odd extension: negative values survive.
  CHECK(c::srgb_transfer::to_linear(-0.5) == -c::srgb_transfer::to_linear(0.5));
  rng r{1};
  for (int i = 0; i < 20000; ++i) {
    const double v = r.uniform(-2, 2);
    REQUIRE(near(c::srgb_transfer::from_linear(c::srgb_transfer::to_linear(v)), v, 1e-14));
    const double step_hi = 1.099 * std::pow(0.018, 0.45) - 0.099;
    if (!(std::fabs(v) >= 0.081 && std::fabs(v) < step_hi))
      REQUIRE(near(c::bt709_transfer::from_linear(c::bt709_transfer::to_linear(v)), v, 1e-14));
    REQUIRE(near(c::bt2020_transfer::from_linear(c::bt2020_transfer::to_linear(v)), v, 1e-14));
    REQUIRE(
        near(c::gamma_transfer<2.4>::from_linear(c::gamma_transfer<2.4>::to_linear(v)), v, 1e-14));
  }
}

TEST_CASE("color: conversions from sRGB equal the reference in every space") {
  for (const vector_row& row : vectors) {
    const cd s{row.srgb[0], row.srgb[1], row.srgb[2]};
    REQUIRE(near(c::convert<c::xyz<c::d65>>(s), row.xyz, 1e-14));
    REQUIRE(near(c::convert<c::lab<c::d65>>(s), row.lab65, 1e-13));
    REQUIRE(near(c::convert<c::lch<c::d65>>(s), row.lch65, 1e-12));
    REQUIRE(near(c::convert<c::oklab>(s), row.oklab, 1e-14));
    REQUIRE(near(c::convert<c::oklch>(s), row.oklch, 1e-12));
    REQUIRE(near(c::convert<c::display_p3>(s), row.p3, 1e-14));
    REQUIRE(near(c::convert<c::lab<c::d50>>(s, c::bradford{}), row.lab50, 1e-13));
    // And back.
    REQUIRE(near(c::convert<c::srgb>(
                     c::color<c::lab<c::d65>, double>{row.lab65[0], row.lab65[1], row.lab65[2]}),
                 row.srgb, 1e-12));
    REQUIRE(near(
        c::convert<c::srgb>(c::color<c::oklch, double>{row.oklch[0], row.oklch[1], row.oklch[2]}),
        row.srgb, 1e-12));
  }
}

TEST_CASE("color: published values: Ottosson's Oklab table and CSS Color 4") {
  // Ottosson (2020) prints XYZ (D65) -> Oklab to three places.
  const std::array<double, 3> xyz[] = {{0.950, 1.000, 1.089}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  const std::array<double, 3> lab[] = {{1.000, 0.000, 0.000},
                                       {0.450, 1.236, -0.019},
                                       {0.922, -0.671, 0.263},
                                       {0.153, -1.415, -0.449}};
  for (int i = 0; i < 4; ++i) {
    const auto got =
        c::convert<c::oklab>(c::color<c::xyz<c::d65>, double>{xyz[i][0], xyz[i][1], xyz[i][2]});
    for (std::size_t k = 0; k < 3; ++k)
      CHECK(std::fabs(got[k] - lab[i][k]) <= 0.0015);
  }
  // CSS Color 4: sRGB red is lab(54.29 80.8 69.89) (D50, Bradford).
  const auto red = c::convert<c::lab<c::d50>>(cd{1, 0, 0}, c::bradford{});
  CHECK(std::fabs(red[0] - 54.29) < 0.005 && std::fabs(red[1] - 80.80) < 0.01 &&
        std::fabs(red[2] - 69.89) < 0.005);
}

TEST_CASE("color: every space round-trips through every other") {
  rng r{2};
  using L = c::lab<c::d65>;
  for (int i = 0; i < 2000; ++i) {
    // Inside and somewhat outside the sRGB gamut.
    const cd s{r.uniform(-0.2, 1.2), r.uniform(-0.2, 1.2), r.uniform(-0.2, 1.2)};
    const auto back = [&](auto via) {
      using V = decltype(via);
      return c::convert<c::srgb>(c::convert<V>(s));
    };
    const auto ok = [&](const cd& b) {
      return near(b[0], s[0], 1e-11) && near(b[1], s[1], 1e-11) && near(b[2], s[2], 1e-11);
    };
    REQUIRE(ok(back(c::srgb_linear{})));
    REQUIRE(ok(back(c::display_p3{})));
    REQUIRE(ok(back(c::rec2020{})));
    REQUIRE(ok(back(c::rec709{})));
    REQUIRE(ok(back(c::adobe_rgb{})));
    REQUIRE(ok(back(c::xyz<c::d65>{})));
    REQUIRE(ok(back(c::xyy<c::d65>{})));
    REQUIRE(ok(back(L{})));
    REQUIRE(ok(back(c::lch<c::d65>{})));
    REQUIRE(ok(back(c::luv<c::d65>{})));
    REQUIRE(ok(back(c::oklab{})));
    REQUIRE(ok(back(c::oklch{})));
    REQUIRE(ok(back(c::sycc{})));
    REQUIRE(ok(back(c::ycbcr_bt709{})));
    REQUIRE(ok(back(c::ycbcr_bt2020{})));
    REQUIRE(ok(back(c::ycbcr_bt601_525{})));
    REQUIRE(ok(back(c::rec2100_pq{})));
    REQUIRE(ok(back(c::rec2100_hlg{})));
    REQUIRE(ok(back(c::ycbcr<c::rec2100_pq, c::bt2020_luma>{})));
    // Through another white and back, with the same adaptation both ways.
    REQUIRE(ok(c::convert<c::srgb>(c::convert<c::lch<c::d50>>(s, c::cat16{}), c::cat16{})));
  }
  // Black and white survive the spaces that special-case them.
  for (const cd s : {cd{0, 0, 0}, cd{1, 1, 1}}) {
    REQUIRE(near(c::convert<c::srgb>(c::convert<c::xyy<c::d65>>(s)), {s[0], s[1], s[2]}, 1e-14));
    REQUIRE(near(c::convert<c::srgb>(c::convert<c::luv<c::d65>>(s)), {s[0], s[1], s[2]}, 1e-14));
  }
  CHECK(near(c::convert<c::xyy<c::d65>>(cd{0, 0, 0}), {0.3127, 0.3290, 0}, 1e-15));
}

TEST_CASE("color: plans fuse consecutive matrices and stop at the common space") {
  static_assert(c::plan_length<c::srgb, c::srgb> == 0);
  static_assert(c::plan_length<c::srgb_linear, c::display_p3_linear> == 1); // one matrix
  static_assert(c::plan_length<c::srgb, c::display_p3> == 3);         // decode, matrix, encode
  static_assert(c::plan_length<c::lab<c::d65>, c::lch<c::d65>> == 1); // not via XYZ
  static_assert(c::plan_length<c::lch<c::d65>, c::lab<c::d65>> == 1);
  static_assert(c::plan_length<c::srgb, c::oklab> == 3);       // decode, M1, cbrt+M2
  static_assert(c::plan_length<c::display_p3, c::oklab> == 3); // P3 -> LMS is one matrix
  static_assert(c::adapted_plan_length<c::srgb, c::lab<c::d50>, c::bradford> == 3);
  static_assert(c::adapted_plan_length<c::xyz<c::d65>, c::xyz<c::d50>, c::bradford> == 1);
  static_assert(c::adapted_plan_length<c::srgb, c::srgb, c::bradford> == 0); // same white: nothing
  // A change of white is never implicit.
  static_assert(!c::convertible<c::srgb, c::lab<c::d50>>);
  static_assert(!c::convertible<c::acescg, c::srgb>);
  static_assert(c::convertible<c::rec2020, c::oklch>);
  static_assert(c::convertible<c::lab<c::d50>, c::luv<c::d50>>);
  // Y'CbCr: one matrix to its R'G'B'; between two coefficient sets on the same R'G'B',
  // one fused matrix.
  static_assert(c::plan_length<c::ycbcr_bt709, c::rec709> == 1);
  static_assert(c::plan_length<c::ycbcr_bt709, c::ycbcr<c::rec709, c::bt601_luma>> == 1);
  static_assert(c::plan_length<c::sycc, c::srgb> == 1);
  static_assert(c::plan_length<c::ycbcr_bt709, c::srgb> == 4); // matrix, decode, matrix, encode
}

namespace {
struct illuminant_c {
  static constexpr c::chromaticity xy{0.310, 0.316};
};
struct ntsc_1953 {
  static constexpr c::chromaticity red{0.67, 0.33}, green{0.21, 0.71}, blue{0.14, 0.08};
  using white = illuminant_c;
  using transfer = c::bt709_transfer;
};
} // namespace

TEST_CASE("color: Y'CbCr matches the reference and the standards' equations") {
  // tests/reference.py: R'G'B' samples as Y'CbCr, BT.709 and BT.2020 coefficients.
  struct row {
    std::array<double, 3> rgb, y709, y2020;
  };
  const row rows[] = {
      {{1, 0, 0}, {0.2126, -0.11457210605733994, 0.5}, {0.2627, -0.13963006271925162, 0.5}},
      {{0, 1, 0},
       {0.7152, -0.38542789394266006, -0.45415290830581661},
       {0.678, -0.36036993728074838, -0.45978570459785705}},
      {{0, 0, 1}, {0.0722, 0.5, -0.045847091694183388}, {0.0593, 0.5, -0.040214295402142954}},
      {{0.9, 0.6, 0.2},
       {0.6349, -0.23437163181720198, 0.16833883667767336},
       {0.65509, -0.24188901881577549, 0.16608571816085718}},
      {{0.5, 0.5, 0.5}, {0.5, 0, 0}, {0.5, 0, 0}},
      {{0.02, 0.01, 0.03},
       {0.01357, 0.0088542789394266006, 0.0040830581661163322},
       {0.013813, 0.0086036993728074838, 0.0041957140919571409}},
      {{1.2, -0.1, 0.5},
       {0.2197, 0.15105626212545807, 0.62249174498348997},
       {0.27709, 0.11848091846497289, 0.62587142275871423}},
  };
  for (const row& w : rows) {
    const c::color<c::rec709, double> r709{w.rgb[0], w.rgb[1], w.rgb[2]};
    const c::color<c::rec2020, double> r2020{w.rgb[0], w.rgb[1], w.rgb[2]};
    CHECK(near(c::convert<c::ycbcr_bt709>(r709), w.y709, 1e-15));
    CHECK(near(c::convert<c::ycbcr_bt2020>(r2020), w.y2020, 1e-15));
    CHECK(near(c::convert<c::rec709>(c::color<c::ycbcr_bt709, double>{w.y709}), w.rgb, 1e-15));
  }
  // Across systems: BT.709 Y'CbCr to sRGB is the BT.709 inverse OETF, then the sRGB OETF
  // (same primaries and white).
  CHECK(near(c::convert<c::srgb>(c::color<c::ycbcr_bt709, double>{0.5, 0.1, -0.05}),
             {0.47287704673275067, 0.55080215839874921, 0.7171883854320645}, 1e-14));
  // Coefficients derived from the primaries; the standard prints them to four digits.
  CHECK(near(c::luma_from_primaries<c::srgb_definition>::kr, 0.21263900587151036, 1e-15));
  CHECK(near(c::luma_from_primaries<c::srgb_definition>::kb, 0.072192315360733715, 1e-15));
  CHECK(near(c::luma_from_primaries<c::rec2020_definition>::kr, 0.2627, 1e-4));
  // BT.601's 0.299, 0.114 come from the 1953 NTSC primaries and illuminant C, not from
  // the SMPTE C or EBU primaries its signals are actually made with (Kr 0.212 there).
  CHECK(near(c::luma_from_primaries<ntsc_1953>::kr, 0.299, 2e-3));
  CHECK(near(c::luma_from_primaries<ntsc_1953>::kb, 0.114, 2e-3));
  CHECK(near(c::luma_from_primaries<c::bt601_525_definition>::kr, 0.2124, 1e-3));
  // White and black are Y' = 1 and 0 with no chroma, for every coefficient set.
  const auto gray = [](auto space, double v) {
    using S = decltype(space);
    const auto y = c::convert<S>(c::color<typename S::parent, double>{v, v, v});
    return near(y, {v, 0, 0}, 1e-15);
  };
  CHECK(gray(c::sycc{}, 1));
  CHECK(gray(c::ycbcr_bt709{}, 1));
  CHECK(gray(c::ycbcr_bt2020{}, 1));
  CHECK(gray(c::ycbcr_bt601_625{}, 0));
}

namespace {
using codes = std::array<std::uint16_t, 3>;

bool same_codes(const codes& got, const codes& want) {
  const bool ok = got == want;
  if (!ok)
    std::printf("  got %u %u %u want %u %u %u\n", got[0], got[1], got[2], want[0], want[1],
                want[2]);
  return ok;
}
#define CHECK_CODES(...) CHECK(same_codes(__VA_ARGS__))
#define REQUIRE_CODES(...) REQUIRE(same_codes(__VA_ARGS__))

template <unsigned Bits, c::signal_range R, class S>
codes bar(double r, double g, double b) {
  const auto y = c::convert<S>(c::color<typename S::parent, double>{r, g, b});
  return c::quantize_signal<Bits, R>(y);
}
} // namespace

TEST_CASE("color: signal codes match the published colour bars") {
  using enum c::signal_range;
  // 100% bars, 8-bit narrow range, BT.601 (white, yellow, cyan, green, magenta, red, blue,
  // black).
  using y601 = c::ycbcr_bt601_525;
  CHECK_CODES(bar<8, narrow, y601>(1, 1, 1), (codes{235, 128, 128}));
  CHECK_CODES(bar<8, narrow, y601>(1, 1, 0), (codes{210, 16, 146}));
  CHECK_CODES(bar<8, narrow, y601>(0, 1, 1), (codes{170, 166, 16}));
  CHECK_CODES(bar<8, narrow, y601>(0, 1, 0), (codes{145, 54, 34}));
  CHECK_CODES(bar<8, narrow, y601>(1, 0, 1), (codes{106, 202, 222}));
  CHECK_CODES(bar<8, narrow, y601>(1, 0, 0), (codes{81, 90, 240}));
  CHECK_CODES(bar<8, narrow, y601>(0, 0, 1), (codes{41, 240, 110}));
  CHECK_CODES(bar<8, narrow, y601>(0, 0, 0), (codes{16, 128, 128}));
  // SMPTE RP 219 (BT.709), 100% bars at 8 and 10 bits.
  using y709 = c::ycbcr_bt709;
  CHECK_CODES(bar<8, narrow, y709>(1, 1, 0), (codes{219, 16, 138}));
  CHECK_CODES(bar<8, narrow, y709>(0, 1, 1), (codes{188, 154, 16}));
  CHECK_CODES(bar<8, narrow, y709>(0, 1, 0), (codes{173, 42, 26}));
  CHECK_CODES(bar<8, narrow, y709>(1, 0, 1), (codes{78, 214, 230}));
  CHECK_CODES(bar<8, narrow, y709>(1, 0, 0), (codes{63, 102, 240}));
  CHECK_CODES(bar<8, narrow, y709>(0, 0, 1), (codes{32, 240, 118}));
  CHECK_CODES(bar<10, narrow, y709>(1, 1, 1), (codes{940, 512, 512}));
  CHECK_CODES(bar<10, narrow, y709>(1, 1, 0), (codes{877, 64, 553}));
  CHECK_CODES(bar<10, narrow, y709>(0, 1, 1), (codes{754, 615, 64}));
  CHECK_CODES(bar<10, narrow, y709>(0, 1, 0), (codes{691, 167, 105}));
  CHECK_CODES(bar<10, narrow, y709>(1, 0, 1), (codes{313, 857, 919}));
  CHECK_CODES(bar<10, narrow, y709>(1, 0, 0), (codes{250, 409, 960}));
  CHECK_CODES(bar<10, narrow, y709>(0, 0, 1), (codes{127, 960, 471}));
  CHECK_CODES(bar<10, narrow, y709>(0, 0, 0), (codes{64, 512, 512}));
  // JFIF / sYCC full range: red is Y 76, Cb 85, Cr 255 (255.5, clipped).
  CHECK_CODES(bar<8, full, c::sycc>(1, 0, 0), (codes{76, 85, 255}));
  CHECK_CODES(bar<8, full, c::sycc>(1, 1, 1), (codes{255, 128, 128}));
  CHECK_CODES(bar<8, full, c::sycc>(0, 0, 0), (codes{0, 128, 128}));
  // BT.2100 full range, 10 bits: chroma zero is 512.
  CHECK_CODES(bar<10, full, c::ycbcr_bt2020>(0.5, 0.5, 0.5), (codes{512, 512, 512}));
  // Narrow-range R'G'B'.
  CHECK_CODES(c::quantize_signal<8, narrow>(c::color<c::rec709, double>{1, 0.5, 0}),
              (codes{235, 126, 16}));
  CHECK_CODES(c::quantize_signal<12, narrow>(c::color<c::rec709, double>{1, 0, 0}),
              (codes{3760, 256, 256}));
}

TEST_CASE("color: PQ and HLG match the reference and BT.2408") {
  // tests/reference.py (mpmath).
  const double nits[] = {0.1, 100, 203, 1000, 10000};
  const double pq[] = {0.06233686566269588, 0.50807842151739486, 0.58068888104160784,
                       0.75182709624704177, 1.0};
  for (int i = 0; i < 5; ++i) {
    CHECK(near(c::pq_inverse_eotf(nits[i]), pq[i], 1e-14));
    CHECK(near(c::pq_eotf(pq[i]), nits[i], 1e-12));
  }
  CHECK(near(c::pq_eotf(0.25), 5.1541760098330526, 1e-13));
  CHECK(near(c::pq_eotf(0.5), 92.245708994064079, 1e-13));
  CHECK(near(c::pq_eotf(0.75), 983.37785558709773, 1e-13));
  // ST 2084's ends: 0 cd/m^2 is c1^m2, not 0; signals below it decode to 0.
  CHECK(c::pq_inverse_eotf(0) > 7e-7);
  CHECK(c::pq_inverse_eotf(0) < 8e-7);
  CHECK_EQ(c::pq_eotf(5e-7), 0.0);
  CHECK(near(c::pq_eotf(1), 10000, 1e-13));
  // NaN propagates (review M3T-18: pq_eotf gave 0, the OOTFs a mix of NaN and zeros).
  const double qnan = std::numeric_limits<double>::quiet_NaN();
  CHECK(std::isnan(c::pq_eotf(qnan)));
  const auto o = c::hlg_ootf(c::color<c::rec2100_hlg_scene, double>{qnan, 0.2, 0.1});
  CHECK(std::isnan(o[0]) && std::isnan(o[1]) && std::isnan(o[2]));
  const auto inv = c::hlg_inverse_ootf(c::color<c::rec2100_linear, double>{0.5, qnan, 0.1});
  CHECK(std::isnan(inv[0]) && std::isnan(inv[1]) && std::isnan(inv[2]));
  // As a space: linear 1 is 203 cd/m^2 (BT.2408), so reference white is PQ 0.58.
  const auto white = c::convert<c::rec2100_pq>(c::color<c::rec2100_linear, double>{1, 1, 1});
  CHECK(near(white, {0.58068888104160784, 0.58068888104160784, 0.58068888104160784}, 1e-14));
  CHECK(near(c::convert<c::rec2100_linear>(c::color<c::rec2100_pq, double>{1, 1, 1}),
             {10000.0 / 203, 10000.0 / 203, 10000.0 / 203}, 1e-13));
  // sRGB white is HDR reference white.
  CHECK(near(c::convert<c::rec2100_pq>(cd{1, 1, 1}),
             {0.58068888104160784, 0.58068888104160784, 0.58068888104160784}, 1e-13));
  using pq1000 = c::pq_transfer<1000.0>;
  CHECK(near(pq1000::from_linear(1), 0.75182709624704177, 1e-14));

  // HLG OETF: continuous at 1/12 (0.5 on both sides), and the reference.
  CHECK(near(c::hlg_transfer::from_linear(1.0 / 12), 0.5, 1e-15));
  CHECK(near(c::hlg_transfer::to_linear(0.5), 1.0 / 12, 1e-15));
  CHECK(near(c::hlg_transfer::from_linear(std::nextafter(1.0 / 12, 1.0)), 0.5, 1e-14));
  const double scene[] = {0.01, 0.2, 0.5, 1};
  const double hlg[] = {0.17320508075688773, 0.69389426864383282, 0.87164347087417718,
                        0.99999999506613058};
  for (int i = 0; i < 4; ++i) {
    CHECK(near(c::hlg_transfer::from_linear(scene[i]), hlg[i], 1e-15));
    CHECK(near(c::hlg_transfer::to_linear(hlg[i]), scene[i], 1e-14));
  }
  CHECK(near(c::hlg_transfer::to_linear(0.75), 0.26496256042100718, 1e-15));

  // System gamma: 1.2 at 1000 cd/m^2, the BT.2100 formula from 400 to 2000, BT.2390's
  // extension outside.
  CHECK(near(c::hlg_system_gamma(1000), 1.2, 1e-15));
  CHECK(near(c::hlg_system_gamma(400), 1.0328651963577442, 1e-15));
  // The step at 400 is downward (review M3T-17): just below, BT.2100's formula is higher.
  CHECK(c::hlg_system_gamma(399.999) > 1.044);
  CHECK(c::hlg_system_gamma(399.999) > c::hlg_system_gamma(400));
  CHECK(near(c::hlg_system_gamma(2000), 1.3264325981788721, 1e-15));
  CHECK(near(c::hlg_system_gamma(4000), 1.4811852, 1e-15));

  // BT.2408: HLG 75% gray is 203 cd/m^2 on a 1000 cd/m^2 display.
  const auto gray =
      c::convert<c::rec2100_hlg_scene>(c::color<c::rec2100_hlg, double>{0.75, 0.75, 0.75});
  const auto shown = c::hlg_ootf(gray, 1000);
  CHECK(near(shown, {203.15214593754532 / 203, 203.15214593754532 / 203, 203.15214593754532 / 203},
             1e-14));
  // The OOTF of a colour, and its inverse at several peaks.
  CHECK(near(c::hlg_ootf(c::color<c::rec2100_hlg_scene, double>{0.5, 0.2, 0.1}),
             {1.8996268862039895, 0.75985075448159581, 0.3799253772407979}, 1e-14));
  rng r{9};
  for (int i = 0; i < 1000; ++i) {
    const c::color<c::rec2100_hlg_scene, double> e{r.uniform(), r.uniform(), r.uniform()};
    for (const double peak : {400.0, 1000.0, 2000.0, 4000.0})
      REQUIRE(near(c::hlg_inverse_ootf(c::hlg_ootf(e, peak), peak), {e[0], e[1], e[2]}, 1e-13));
  }
  const c::color<c::rec2100_hlg_scene, double> black{0, 0, 0};
  CHECK(near(c::hlg_ootf(black), {0, 0, 0}, 0));
  CHECK(near(c::hlg_inverse_ootf(c::hlg_ootf(black)), {0, 0, 0}, 0));
  // Transcoding HLG to PQ: reference white lands on PQ's reference white.
  const auto pq_gray = c::convert<c::rec2100_pq>(shown);
  CHECK(near(pq_gray[0], c::pq_inverse_eotf(203.15214593754532), 1e-14));
  // Constant evaluation.
  static_assert(c::pq_inverse_eotf(10000) > 0.999999 && c::pq_inverse_eotf(10000) < 1.000001);
}

TEST_CASE("color: signal codes round-trip, clip to the carried range and never round twice") {
  using enum c::signal_range;
  using Y = c::ycbcr_bt709;
  // Every 8-bit code a narrow-range signal may carry (1 to 254, footroom and headroom
  // included) and every full-range code survives dequantize then quantize.
  for (std::uint16_t d = 0; d < 256; ++d) {
    const codes in{d, d, d};
    const codes narrow_want{std::uint16_t(d == 0     ? 1
                                          : d == 255 ? 254
                                                     : d),
                            std::uint16_t(d == 0     ? 1
                                          : d == 255 ? 254
                                                     : d),
                            std::uint16_t(d == 0     ? 1
                                          : d == 255 ? 254
                                                     : d)};
    REQUIRE_CODES(c::quantize_signal<8, narrow>(c::dequantize_signal<8, narrow, Y, double>(in)),
                  narrow_want);
    REQUIRE_CODES(c::quantize_signal<8, full>(c::dequantize_signal<8, full, Y, double>(in)), in);
    REQUIRE_CODES(c::quantize_signal<8, full>(c::dequantize_signal<8, full, Y, float>(in)), in);
  }
  for (std::uint16_t d = 4; d < 1020; ++d) {
    const codes in{d, d, d};
    REQUIRE_CODES(c::quantize_signal<10, narrow>(c::dequantize_signal<10, narrow, Y, float>(in)),
                  in);
  }
  for (std::uint32_t d = 0; d < 65536; d += 7) {
    const auto v = static_cast<std::uint16_t>(d);
    const codes in{v, v, v};
    REQUIRE_CODES(c::quantize_signal<16, full>(c::dequantize_signal<16, full, Y, double>(in)), in);
  }
  // Values outside the nominal range decode outside it: footroom and headroom are kept.
  const auto super = c::dequantize_signal<8, narrow, Y, double>(codes{254, 1, 254});
  CHECK(super[0] > 1);
  CHECK(super[1] < -0.5);
  CHECK(super[2] > 0.5);
  // Clipping: far outside, NaN.
  const double nan = std::nan("");
  CHECK_CODES(c::quantize_signal<8, narrow>(c::color<Y, double>{5, -3, 3}), (codes{254, 1, 254}));
  CHECK_CODES(c::quantize_signal<10, narrow>(c::color<Y, double>{-1, 1, -1}), (codes{4, 1019, 4}));
  CHECK_CODES(c::quantize_signal<8, full>(c::color<Y, double>{2, -1, 1}), (codes{255, 0, 255}));
  CHECK_CODES(c::quantize_signal<8, narrow>(c::color<Y, double>{nan, nan, nan}),
              (codes{16, 128, 128}));
  CHECK_CODES(c::quantize_signal<8, full>(c::color<c::srgb, double>{nan, 0, 1}),
              (codes{0, 0, 255}));
  // Round half up, at the exact half: E' = 0.5/219 is code 16.5 -> 17; just below, 16.
  CHECK_EQ((c::quantize_signal<8, narrow>(c::color<Y, double>{0.5 / 219, 0, 0})[0]), 17);
  CHECK_EQ((c::quantize_signal<8, narrow>(c::color<Y, double>{0.4999 / 219, 0, 0})[0]), 16);
  // In constant evaluation too.
  static_assert(c::quantize_signal<8, narrow>(c::color<Y, double>{1, 0, 0})[0] == 235);
}

TEST_CASE("color: chromatic adaptation maps white to white and matches the reference") {
  const c::mat3 b = c::adaptation_matrix<c::bradford, c::d65, c::d50>();
  const double want[9] = {1.0479297925449966,     0.022946870601609526, -0.050192266289205193,
                          0.029627808770055674,   0.99043442675388007,  -0.01707379906341879,
                          -0.0092430406462045211, 0.015055191490298163, 0.75187428142813698};
  for (int i = 0; i < 9; ++i)
    CHECK(near(b.m[i / 3][i % 3], want[i], 1e-14));
  const auto white50 = c::white_xyz<c::d50>;
  const auto check_white = [&](auto method) {
    const auto w =
        c::convert<c::xyz<c::d50>>(c::color<c::xyz<c::d65>, double>{c::white_xyz<c::d65>}, method);
    return near(w, white50, 1e-15);
  };
  CHECK(check_white(c::bradford{}));
  CHECK(check_white(c::cat02{}));
  CHECK(check_white(c::cat16{}));
  CHECK(check_white(c::von_kries{}));
  CHECK(check_white(c::xyz_scaling{}));
  // sRGB white is Lab (100, 0, 0) under D50 after adaptation.
  CHECK(near(c::convert<c::lab<c::d50>>(cd{1, 1, 1}, c::bradford{}), {100, 0, 0}, 1e-12));
}

TEST_CASE("color: conversion runs in constant evaluation") {
  constexpr auto ok = c::convert<c::oklab>(cd{1, 0, 0});
  static_assert(ok[0] > 0.627955 && ok[0] < 0.627956);
  constexpr auto lab = c::convert<c::lab<c::d50>>(cd{1, 0, 0}, c::bradford{});
  static_assert(lab[0] > 54.29 && lab[0] < 54.291);
  CHECK(near(ok, vectors[0].oklab, 1e-15));
}

TEST_CASE("color: float colors are the double result rounded once") {
  rng r{3};
  for (int i = 0; i < 10000; ++i) {
    const c::color<c::srgb, float> f{static_cast<float>(r.uniform()),
                                     static_cast<float>(r.uniform()),
                                     static_cast<float>(r.uniform())};
    const auto got = c::convert<c::oklch>(f);
    const auto want = c::convert<c::oklch>(c::color_cast<double>(f));
    for (std::size_t k = 0; k < 3; ++k)
      REQUIRE(got[k] == static_cast<float>(want[k]));
  }
}

TEST_CASE("color: CIEDE2000 matches Sharma's 34 test pairs") {
  const double data[34][7] = {
      {50.0000, 2.6772, -79.7751, 50.0000, 0.0000, -82.7485, 2.0425},
      {50.0000, 3.1571, -77.2803, 50.0000, 0.0000, -82.7485, 2.8615},
      {50.0000, 2.8361, -74.0200, 50.0000, 0.0000, -82.7485, 3.4412},
      {50.0000, -1.3802, -84.2814, 50.0000, 0.0000, -82.7485, 1.0000},
      {50.0000, -1.1848, -84.8006, 50.0000, 0.0000, -82.7485, 1.0000},
      {50.0000, -0.9009, -85.5211, 50.0000, 0.0000, -82.7485, 1.0000},
      {50.0000, 0.0000, 0.0000, 50.0000, -1.0000, 2.0000, 2.3669},
      {50.0000, -1.0000, 2.0000, 50.0000, 0.0000, 0.0000, 2.3669},
      {50.0000, 2.4900, -0.0010, 50.0000, -2.4900, 0.0009, 7.1792},
      {50.0000, 2.4900, -0.0010, 50.0000, -2.4900, 0.0010, 7.1792},
      {50.0000, 2.4900, -0.0010, 50.0000, -2.4900, 0.0011, 7.2195},
      {50.0000, 2.4900, -0.0010, 50.0000, -2.4900, 0.0012, 7.2195},
      {50.0000, -0.0010, 2.4900, 50.0000, 0.0009, -2.4900, 4.8045},
      {50.0000, -0.0010, 2.4900, 50.0000, 0.0010, -2.4900, 4.8045},
      {50.0000, -0.0010, 2.4900, 50.0000, 0.0011, -2.4900, 4.7461},
      {50.0000, 2.5000, 0.0000, 50.0000, 0.0000, -2.5000, 4.3065},
      {50.0000, 2.5000, 0.0000, 73.0000, 25.0000, -18.0000, 27.1492},
      {50.0000, 2.5000, 0.0000, 61.0000, -5.0000, 29.0000, 22.8977},
      {50.0000, 2.5000, 0.0000, 56.0000, -27.0000, -3.0000, 31.9030},
      {50.0000, 2.5000, 0.0000, 58.0000, 24.0000, 15.0000, 19.4535},
      {50.0000, 2.5000, 0.0000, 50.0000, 3.1736, 0.5854, 1.0000},
      {50.0000, 2.5000, 0.0000, 50.0000, 3.2972, 0.0000, 1.0000},
      {50.0000, 2.5000, 0.0000, 50.0000, 1.8634, 0.5757, 1.0000},
      {50.0000, 2.5000, 0.0000, 50.0000, 3.2592, 0.3350, 1.0000},
      {60.2574, -34.0099, 36.2677, 60.4626, -34.1751, 39.4387, 1.2644},
      {63.0109, -31.0961, -5.8663, 62.8187, -29.7946, -4.0864, 1.2630},
      {61.2901, 3.7196, -5.3901, 61.4292, 2.2480, -4.9620, 1.8731},
      {35.0831, -44.1164, 3.7933, 35.0232, -40.0716, 1.5901, 1.8645},
      {22.7233, 20.0904, -46.6940, 23.0331, 14.9730, -42.5619, 2.0373},
      {36.4612, 47.8580, 18.3852, 36.2715, 50.5065, 21.2231, 1.4146},
      {90.8027, -2.0831, 1.4410, 91.1528, -1.6435, 0.0447, 1.4441},
      {90.9257, -0.5406, -0.9208, 88.6381, -0.8985, -0.7239, 1.5381},
      {6.7747, -0.2908, -2.4247, 5.8714, -0.0985, -2.2286, 0.6377},
      {2.0776, 0.0795, -1.1350, 0.9033, -0.0636, -0.5514, 0.9082},
  };
  using lab = c::color<c::lab<c::d65>, double>;
  for (const auto& d : data) {
    const lab x{d[0], d[1], d[2]}, y{d[3], d[4], d[5]};
    const double e = c::delta_e_2000(x, y);
    if (std::fabs(e - d[6]) > 0.5e-4)
      std::printf("  %g %g %g / %g %g %g: %.6f want %.4f\n", d[0], d[1], d[2], d[3], d[4], d[5], e,
                  d[6]);
    REQUIRE(std::fabs(e - d[6]) <= 0.5e-4);
    REQUIRE(near(c::delta_e_2000(y, x), e, 1e-14)); // symmetric
  }
}

TEST_CASE("color: Delta E 76, 94 and OK") {
  using lab = c::color<c::lab<c::d50>, double>;
  CHECK(c::delta_e_76(lab{50, 0, 0}, lab{53, 4, 0}) == 5.0);
  // With a neutral reference, 94's weights are 1: it equals 76.
  CHECK(near(c::delta_e_94(lab{50, 0, 0}, lab{53, 4, 0}), 5.0, 1e-15));
  // Textiles halve the lightness term.
  CHECK(near(c::delta_e_94(lab{50, 0, 0}, lab{54, 0, 0}, c::textiles), 2.0, 1e-15));
  // Not symmetric: the reference's chroma sets the weights.
  const lab a{50, 40, 10}, b{55, 30, 20};
  CHECK(c::delta_e_94(a, b) != c::delta_e_94(b, a));
  // By hand: C1 = sqrt(1700), C2 = sqrt(1300), dH^2 = 200 - (C1 - C2)^2.
  const double c1 = std::sqrt(1700.0), c2 = std::sqrt(1300.0), dc = c1 - c2;
  const double want = std::sqrt(25 + std::pow(dc / (1 + 0.045 * c1), 2) +
                                (200 - dc * dc) / std::pow(1 + 0.015 * c1, 2));
  CHECK(near(c::delta_e_94(a, b), want, 1e-14));
  using ok = c::color<c::oklab, double>;
  CHECK(near(c::delta_e_ok(ok{0.5, 0.1, 0}, ok{0.5, 0.1, 0.02}), 0.02, 1e-15));
}

TEST_CASE("color: clip and in_gamut, NaN included") {
  CHECK(c::in_gamut(cd{0, 0.5, 1}));
  CHECK(!c::in_gamut(cd{0, 0.5, 1.0000001}));
  CHECK(!c::in_gamut(cd{-1e-300, 0.5, 1}));
  CHECK(!c::in_gamut(cd{std::nan(""), 0.5, 1}));
  const cd k = c::clip(cd{-0.5, std::nan(""), 7});
  CHECK(k[0] == 0 && k[1] == 0 && k[2] == 1);
}

TEST_CASE("color: gamut mapping follows CSS Color 4") {
  using p3 = c::color<c::display_p3, double>;
  // In gamut: unchanged (to conversion precision).
  const cd inside = c::gamut_map<c::srgb>(p3{0.5, 0.4, 0.3});
  CHECK(near(inside,
             {c::convert<c::srgb>(p3{0.5, 0.4, 0.3})[0], c::convert<c::srgb>(p3{0.5, 0.4, 0.3})[1],
              c::convert<c::srgb>(p3{0.5, 0.4, 0.3})[2]},
             1e-15));
  rng r{4};
  for (int i = 0; i < 3000; ++i) {
    const p3 x{r.uniform(), r.uniform(), r.uniform()};
    const cd m = c::gamut_map<c::srgb>(x);
    REQUIRE(c::in_gamut(m));
    // Lightness kept within a JND; hue kept where there is chroma to have one.
    const auto o = c::convert<c::oklch>(x), g = c::convert<c::oklch>(m);
    REQUIRE(std::fabs(o[0] - g[0]) < 0.02);
    REQUIRE(g[1] <= o[1] + 0.02);
    // Never worse than plain clipping, in deltaEOK from the original.
    const double e_map = c::delta_e_ok(c::convert<c::oklab>(m), c::convert<c::oklab>(x));
    const double e_clip = c::delta_e_ok(c::convert<c::oklab>(c::clip(c::convert<c::srgb>(x))),
                                        c::convert<c::oklab>(x));
    REQUIRE(e_map <= e_clip + 0.02);
  }
  // Out of range lightness: white and black.
  CHECK(c::gamut_map<c::srgb>(c::color<c::oklch, double>{1.2, 0.3, 40}) == cd{1, 1, 1});
  CHECK(c::gamut_map<c::srgb>(c::color<c::oklch, double>{-0.1, 0.3, 40}) == cd{0, 0, 0});
  // Inputs that cannot converge stop at the step bound.
  const cd wild = c::gamut_map<c::srgb>(c::color<c::oklch, double>{0.5, 1e300, 40});
  CHECK(c::in_gamut(wild));
  const cd nan = c::gamut_map<c::srgb>(c::color<c::oklch, double>{0.5, std::nan(""), 40});
  CHECK(c::in_gamut(nan));
  // Mapping into a wider gamut changes nothing.
  CHECK(c::in_gamut(c::gamut_map<c::rec2020>(cd{1, 0, 0})));
}

TEST_CASE("color: quantization rounds to nearest even and saturates") {
  CHECK(c::quantize_unorm(0.5, 8) == 128); // 127.5: ties to even
  CHECK(c::quantize_unorm(1.5 / 255, 8) == 2);
  CHECK(c::quantize_unorm(2.5 / 255, 8) == 2);
  CHECK(c::quantize_unorm(-0.1, 8) == 0);
  CHECK(c::quantize_unorm(std::nan(""), 8) == 0);
  CHECK(c::quantize_unorm(7.0, 10) == 1023);
  CHECK(c::quantize_unorm(1.0, 16) == 65535);
  using f = c::color<c::srgb, float>;
  CHECK(c::encode<c::r5g6b5>(f{1, 0, 0}) == 0xf800);
  CHECK(c::encode<c::r5g6b5>(f{0, 1, 0}) == 0x07e0);
  CHECK(c::encode<c::r10g10b10a2>(f{1, 0, 0}, 1.0f) == 0xc00003ffu);
  CHECK(c::encode<c::b8g8r8x8>(f{1, 0.5f, 0}) == 0x00ff8000u); // x bits zero
  // Every 8-bit code decodes and re-encodes to itself, in every 8-bit format.
  for (std::uint32_t v = 0; v < 256; ++v) {
    const std::uint32_t w = v | ((255 - v) << 8) | ((v ^ 0x5a) << 16) | ((v * 7 & 255) << 24);
    REQUIRE(c::encode<c::r8g8b8a8>(c::decode<c::r8g8b8a8, c::srgb>(w),
                                   c::decode_alpha<c::r8g8b8a8>(w)) == w);
    REQUIRE(c::encode<c::b8g8r8a8>(c::decode<c::b8g8r8a8, c::srgb>(w),
                                   c::decode_alpha<c::b8g8r8a8>(w)) == w);
    REQUIRE(c::encode<c::r8g8b8>(c::decode<c::r8g8b8, c::srgb>(w & 0xffffff)) == (w & 0xffffff));
  }
  for (std::uint32_t w = 0; w < 65536; ++w)
    REQUIRE(c::encode<c::r5g6b5>(c::decode<c::r5g6b5, c::srgb>(static_cast<std::uint16_t>(w))) ==
            w);
  rng r{5};
  for (int i = 0; i < 100000; ++i) {
    const auto w = static_cast<std::uint32_t>(r.next());
    REQUIRE(c::encode<c::r10g10b10a2>(c::decode<c::r10g10b10a2, c::srgb_linear>(w),
                                      c::decode_alpha<c::r10g10b10a2>(w)) == w);
  }
  CHECK(c::decode_alpha<c::b8g8r8x8>(0) == 1.0f);
}

TEST_CASE("color: formats store little-endian, rows refuse short buffers") {
  std::array<std::byte, 4> b{};
  c::store<c::b8g8r8x8>(c::encode<c::b8g8r8x8>(c::color<c::srgb, float>{1, 0.5f, 0}), b);
  CHECK(b[0] == std::byte{0x00} && b[1] == std::byte{0x80} && b[2] == std::byte{0xff} &&
        b[3] == std::byte{0x00});
  CHECK(c::load<c::b8g8r8x8>(b) == 0x00ff8000u);
  std::array<std::byte, 3> b3{};
  c::store<c::r8g8b8>(0x332211u, b3);
  CHECK(b3[0] == std::byte{0x11} && b3[2] == std::byte{0x33});
  const c::color<c::srgb, float> row[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  std::array<std::byte, 8> small{};
  CHECK(!c::encode_row<c::r8g8b8>(std::span<const c::color<c::srgb, float>>(row),
                                  std::span<std::byte>(small)));
  CHECK(small[0] == std::byte{0}); // nothing written
  std::array<std::byte, 9> out{};
  CHECK(c::encode_row<c::r8g8b8>(std::span<const c::color<c::srgb, float>>(row),
                                 std::span<std::byte>(out)));
  CHECK(out[0] == std::byte{0xff} && out[4] == std::byte{0xff} && out[8] == std::byte{0xff});
  std::array<c::color<c::srgb, float>, 3> back{};
  CHECK(c::decode_row<c::r8g8b8>(std::span<const std::byte>(out),
                                 std::span<c::color<c::srgb, float>>(back)));
  CHECK(back[1] == row[1]);
  std::array<c::color<c::srgb, float>, 2> short_out{};
  CHECK(!c::decode_row<c::r8g8b8>(std::span<const std::byte>(out),
                                  std::span<c::color<c::srgb, float>>(short_out)));
}

TEST_CASE("color: interpolation and CSS hue arcs") {
  using lch = c::color<c::oklch, double>;
  const auto hue = [](double h1, double h2, c::hue_arc arc) {
    return c::mix(lch{0.5, 0.1, h1}, lch{0.5, 0.1, h2}, 0.5, arc)[2];
  };
  CHECK(near(hue(50, 330, c::hue_arc::shorter), 10, 1e-12));
  CHECK(near(hue(50, 330, c::hue_arc::longer), 190, 1e-12));
  CHECK(near(hue(50, 100, c::hue_arc::longer), 255, 1e-12));
  CHECK(near(hue(330, 50, c::hue_arc::increasing), 10, 1e-12));
  CHECK(near(hue(50, 330, c::hue_arc::increasing), 190, 1e-12));
  CHECK(near(hue(50, 330, c::hue_arc::decreasing), 10, 1e-12));
  CHECK(near(hue(-30, 390, c::hue_arc::shorter), 0, 1e-12)); // wrapped first: 330 and 30
  CHECK(near(c::mix(lch{0.5, 0, std::nan("")}, lch{0.7, 0.2, 120}, 0.5)[2], 120, 1e-15));
  const cd m = c::mix(cd{0, 0.2, 1}, cd{1, 0.4, 0}, 0.25);
  CHECK(near(m, {0.25, 0.25, 0.75}, 1e-15));
}

TEST_CASE("color: transform objects convert spans and refuse short output") {
  constexpr c::transform<c::srgb, c::oklab, double> t;
  const cd in[2] = {{1, 0, 0}, {0, 0, 1}};
  std::array<c::color<c::oklab, double>, 2> out{};
  CHECK(t.apply(in, out));
  CHECK(near(out[0], vectors[0].oklab, 1e-14));
  CHECK(near(out[1], vectors[2].oklab, 1e-14));
  std::array<c::color<c::oklab, double>, 1> one{};
  CHECK(!t.apply(in, one));
  CHECK(one[0] == (c::color<c::oklab, double>{}));
  constexpr c::transform<c::srgb, c::lab<c::d50>, double, c::bradford> ta;
  CHECK(near(ta(in[0]), vectors[0].lab50, 1e-13));
}

// Regression tests for the adversarial review of 2026-12-09 (plan/adhoc/color.md, R-*).

namespace {
template <class S>
concept unorm_encodable = requires(c::color<S, float> x) { c::encode<c::r8g8b8>(x); };
template <class S>
concept gamut_mappable = requires(c::color<c::srgb, float> x) { c::gamut_map<S>(x); };
} // namespace

TEST_CASE("color: nominal ranges follow the space (R-C3, R-H1)") {
  static_assert(c::rgb_max<c::srgb> == 1.0 && c::rgb_max<c::srgb_linear> == 1.0);
  static_assert(c::rgb_max<c::rec709_linear> == 1.0); // 1 - 2e-16 from the printed curve
  static_assert(c::rgb_max<c::rec2100_hlg_scene> == 1.0);
  static_assert(c::rgb_max<c::rec2100_pq> == 1.0);
  static_assert(c::rgb_max<c::acescg> == vtr::fmath::inf);
  CHECK(near(c::rgb_max<c::rec2100_linear>, 10000.0 / 203, 1e-13));
  // Unorm formats only take unit-range spaces; gamut mapping needs a finite white.
  static_assert(unorm_encodable<c::srgb> && unorm_encodable<c::rec2100_pq>);
  static_assert(!unorm_encodable<c::rec2100_linear> && !unorm_encodable<c::acescg>);
  static_assert(gamut_mappable<c::rec2100_pq> && !gamut_mappable<c::acescg>);

  using hl = c::color<c::rec2100_linear, double>;
  CHECK(c::in_gamut(hl{40, 0.5, 0}));
  CHECK(!c::in_gamut(hl{50, 0.5, 0}));
  CHECK(near(c::clip(hl{60, -1, 2}), {10000.0 / 203, 0, 2}, 1e-13));
  CHECK(c::in_gamut(c::color<c::acescg, double>{1e6, 0, 3}));
  CHECK(near(c::clip(c::color<c::acescg, double>{1e6, -1, 3}), {1e6, 0, 3}, 0));

  // An in-gamut HDR grey (244 cd/m^2) is unchanged: it was mapped to PQ's peak.
  const hl grey{244.0 / 203, 244.0 / 203, 244.0 / 203};
  const auto pq = c::convert<c::rec2100_pq>(grey);
  CHECK(near(c::gamut_map<c::rec2100_pq>(grey), {pq[0], pq[1], pq[2]}, 1e-13)); // via Oklch
  CHECK(near(c::gamut_map<c::rec2100_linear>(hl{4, 4, 4}), {4, 4, 4}, 1e-13));
  // Brighter than the destination's peak: its white, the peak.
  CHECK(near(c::gamut_map<c::rec2100_pq>(hl{100, 100, 100}), {1, 1, 1}, 0));
  // Out of an HDR gamut by chroma: the result is in it, lightness kept within a JND.
  const auto bright_green =
      c::convert<c::rec2100_linear>(c::color<c::xyz<c::d65>, double>{10, 30, 2});
  const auto mapped = c::gamut_map<c::rec2100_linear>(bright_green);
  CHECK(c::in_gamut(mapped));
  CHECK(std::fabs(c::convert<c::oklch>(mapped)[0] - c::convert<c::oklch>(bright_green)[0]) < 0.02);
  // SDR is unchanged: lightness at or above 1 is white.
  CHECK(near(c::gamut_map<c::srgb>(c::color<c::oklch, double>{1.2, 0.3, 40}), {1, 1, 1}, 0));
}

TEST_CASE("color: hue wrapping is exact for every finite hue (R-C4)") {
  using lch = c::color<c::oklch, double>;
  // h mod 360 of the doubles, computed with exact rationals.
  CHECK_EQ(c::detail::wrap_degrees(1e30), 16.0);
  CHECK_EQ(c::detail::wrap_degrees(-1e300), 0.0);
  CHECK_EQ(c::detail::wrap_degrees(1.7976931348623157e308), 128.0);
  CHECK_EQ(c::detail::wrap_degrees(-1e22), 80.0);
  CHECK_EQ(c::detail::wrap_degrees(-0x1p-1074), 0.0); // 360 - tiny rounds to 360
  CHECK_EQ(c::detail::wrap_degrees(725.5), 5.5);
  CHECK_EQ(c::detail::wrap_degrees(-30.0), 330.0);
  const double h = c::mix(lch{0.5, 0.1, 1e30}, lch{0.5, 0.1, 10}, 0.5)[2];
  CHECK(h >= 0 && h < 360);
  CHECK(near(h, 13, 1e-12)); // between 16 and 10
  static_assert(c::detail::wrap_degrees(1e300) >= 0);
}

TEST_CASE("color: PQ beyond its range stays finite and invertible (R-C5)") {
  for (const double e : {1.0, 1.5, 1.99, 2.0, 2.5, 10.0, 1e6}) {
    const double l = c::pq_eotf(e);
    REQUIRE(std::isfinite(l));
    REQUIRE(near(c::pq_inverse_eotf(l), e, 1e-14));
    REQUIRE(near(c::pq_eotf(-e), -l, 0));
  }
  // Continuous and increasing through 1.
  CHECK(c::pq_eotf(1.0) == 10000.0);
  CHECK(c::pq_eotf(std::nextafter(1.0, 2.0)) > 10000.0);
  CHECK(c::pq_eotf(std::nextafter(1.0, 0.0)) <= 10000.0);
  CHECK(c::pq_eotf(0.999) < 10000.0);
  CHECK(near(c::pq_eotf(1.001), 10000 + 95.5, 1e-3)); // the tangent's slope, ~95540 per unit
  CHECK(near(c::pq_inverse_eotf(20000), 1 + 10000 / ((c::pq_eotf(1.001) - 10000) / 0.001), 1e-6));
  const auto s = c::convert<c::srgb>(c::color<c::rec2100_pq, double>{2.1, 0.5, 0.5});
  CHECK(std::isfinite(s[0]) && std::isfinite(s[1]) && std::isfinite(s[2]));
}

TEST_CASE("color: xyY keeps Y of an imaginary color with X + Y + Z = 0 (R-C6)") {
  const auto v = c::convert<c::xyy<c::d65>>(c::color<c::xyz<c::d65>, double>{-1, 1, 0});
  CHECK(near(v, {0.3127, 0.3290, 1}, 1e-15));
}

TEST_CASE("color: transform::apply refuses overlapping spans (R-P1)") {
  constexpr c::transform<c::srgb, c::srgb_linear, double> t;
  std::array<cd, 4> buf{{{0.1, 0.2, 0.3}, {0.4, 0.5, 0.6}, {0.7, 0.8, 0.9}, {1, 1, 1}}};
  using lin = c::color<c::srgb_linear, double>;
  // Pointers only: apply refuses before reading or writing through them.
  auto* alias = reinterpret_cast<lin*>(buf.data()); // NOLINT(*-reinterpret-cast)
  const std::span<const cd> in(buf.data(), 3);
  CHECK(!t.apply(in, std::span<lin>(alias, 3)));     // the same memory
  CHECK(!t.apply(in, std::span<lin>(alias + 1, 3))); // shifted by one
  CHECK(!t.apply(std::span<const cd>(buf.data() + 1, 3), std::span<lin>(alias, 3)));
  CHECK(buf[1] == (cd{0.4, 0.5, 0.6})); // untouched
  std::array<lin, 3> out{};
  CHECK(t.apply(in, out));
  CHECK(near(out[1],
             {c::srgb_transfer::to_linear(0.4), c::srgb_transfer::to_linear(0.5),
              c::srgb_transfer::to_linear(0.6)},
             1e-15));
  CHECK(t.apply(std::span<const cd>{}, std::span<lin>(alias, 3))); // nothing to convert
}

TEST_CASE("color: HLG with a non-positive peak and unorm at 0 and 32 bits (R-P2, R-P3)") {
  CHECK(std::isnan(c::hlg_system_gamma(0)));
  CHECK(std::isnan(c::hlg_system_gamma(-100)));
  CHECK(std::isnan(c::hlg_system_gamma(std::nan(""))));
  const c::color<c::rec2100_hlg_scene, double> e{0.5, 0.2, 0.1};
  CHECK(std::isnan(c::hlg_ootf(e, 0)[0]));
  CHECK(std::isnan(c::hlg_inverse_ootf(c::color<c::rec2100_linear, double>{1, 1, 1}, -1)[1]));
  CHECK_EQ(c::quantize_unorm(1.0, 32), 0xffffffffu);
  CHECK_EQ(c::quantize_unorm(0.5, 32), 0x80000000u); // 2147483647.5: ties to even
  CHECK_EQ(c::quantize_unorm(0.7, 0), 0u);
  CHECK(c::dequantize_unorm(0xffffffffu, 32) == 1.0);
  CHECK(c::dequantize_unorm(5, 0) == 0.0);
  static_assert(c::quantize_unorm(1.0, 40) == 0xffffffffu);
}

TEST_CASE("color: display-referred video decodes with BT.1886 (R-H2)") {
  const auto l = c::convert<c::srgb_linear>(c::color<c::rec709_display, double>{0.5, 0.5, 0.5});
  CHECK(near(l, {0.18946457081379978, 0.18946457081379978, 0.18946457081379978}, 1e-15));
  const auto y = c::convert<c::srgb_linear>(c::color<c::ycbcr_bt709_display, double>{0.5, 0, 0});
  CHECK(near(y, {0.18946457081379978, 0.18946457081379978, 0.18946457081379978}, 1e-15));
  // The camera interpretation of the same signal is brighter (no end-to-end gamma).
  CHECK(c::convert<c::srgb_linear>(c::color<c::ycbcr_bt709, double>{0.5, 0, 0})[0] > 0.25);
  static_assert(c::plan_length<c::ycbcr_bt2020_display, c::rec2020_display> == 1);
}
