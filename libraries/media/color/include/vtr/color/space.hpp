// Color values and the spaces they live in (decision 0033).
//
// A color is three numbers and a compile-time space tag: color<srgb, float> is 12 bytes.
// A space tag says what the numbers mean by naming its parent space and the one step
// that connects them; the roots are CIE XYZ for a named reference white. Conversion
// (convert.hpp) walks the tree. Nothing here is instantiated unless a composition names
// it.
//
// Coordinates and scales, per space:
//   rgb<D>, rgb_linear<D>   R, G, B; nominal range [0, 1], values outside it are kept
//   xyz<W>                  X, Y, Z relative: Y = 1 for the reference white
//   xyy<W>                  x, y chromaticity and Y
//   lab<W>                  CIELAB L* (0..100), a*, b*
//   lch<W>                  L*, C*ab, h_ab in degrees [0, 360)
//   luv<W>                  CIELUV L*, u*, v*
//   oklab, oklch            Oklab L (0..1), a, b; Oklch L, C, h in degrees
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <type_traits>

#include <vtr/fmath/fmath.hpp>

namespace vtr::color {

// ---------------------------------------------------------------------------------------
// Small fixed-size linear algebra in double, for compile-time matrix derivation.

using vec3 = std::array<double, 3>;

struct mat3 {
  double m[3][3];

  friend constexpr bool operator==(const mat3&, const mat3&) = default;
};

constexpr vec3 operator*(const mat3& a, const vec3& v) noexcept {
  return {a.m[0][0] * v[0] + a.m[0][1] * v[1] + a.m[0][2] * v[2],
          a.m[1][0] * v[0] + a.m[1][1] * v[1] + a.m[1][2] * v[2],
          a.m[2][0] * v[0] + a.m[2][1] * v[1] + a.m[2][2] * v[2]};
}

constexpr mat3 operator*(const mat3& a, const mat3& b) noexcept {
  mat3 r{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
  return r;
}

constexpr mat3 diagonal(const vec3& d) noexcept {
  return {{{d[0], 0, 0}, {0, d[1], 0}, {0, 0, d[2]}}};
}

inline constexpr mat3 identity3 = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};

// The inverse by cofactors. The matrices inverted here (primaries, adaptation cones,
// Oklab's) are well conditioned; a singular one is a definition error and fails
// constant evaluation (division by zero).
constexpr mat3 inverse(const mat3& a) noexcept {
  const auto& m = a.m;
  const double c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
  const double c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
  const double c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
  const double det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
  const double k = 1.0 / det;
  return {{{c00 * k, (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * k,
            (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * k},
           {c01 * k, (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * k,
            (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * k},
           {c02 * k, (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * k,
            (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * k}}};
}

// ---------------------------------------------------------------------------------------
// The value.

template <class Space, std::floating_point T = float>
  requires(std::same_as<T, float> || std::same_as<T, double>)
struct color {
  using space = Space;
  using value_type = T;

  std::array<T, 3> c;

  constexpr T& operator[](std::size_t i) noexcept { return c[i]; }
  constexpr const T& operator[](std::size_t i) const noexcept { return c[i]; }

  friend constexpr bool operator==(const color&, const color&) = default;
};

// The same color with another number type (rounding when narrowing to float).
template <class U, class S, class T>
constexpr color<S, U> color_cast(const color<S, T>& c) noexcept {
  return {{static_cast<U>(c.c[0]), static_cast<U>(c.c[1]), static_cast<U>(c.c[2])}};
}

// ---------------------------------------------------------------------------------------
// Reference whites: a tag with the white's chromaticity. Custom whites are any type with
// `static constexpr chromaticity xy`.

struct chromaticity {
  double x;
  double y;
};

template <class W>
concept white_point = requires {
  { W::xy } -> std::convertible_to<chromaticity>;
};

// XYZ of a white with Y = 1.
template <white_point W>
inline constexpr vec3 white_xyz = {W::xy.x / W::xy.y, 1.0, (1.0 - W::xy.x - W::xy.y) / W::xy.y};

// CIE D65 and D50 at the four-digit chromaticities the RGB standards and CSS Color 4 use
// (IEC 61966-2-1, ITU-R BT.709 and BT.2020: 0.3127, 0.3290; ICC and CSS D50: 0.3457,
// 0.3585). CIE 15's five-digit values differ in the fifth digit.
struct d65 {
  static constexpr chromaticity xy{0.3127, 0.3290};
};
struct d50 {
  static constexpr chromaticity xy{0.3457, 0.3585};
};
// The ACES white (SMPTE ST 2065-1), for ACES RGB definitions.
struct aces_white {
  static constexpr chromaticity xy{0.32168, 0.33767};
};

// ---------------------------------------------------------------------------------------
// Transfer functions: encoded value <-> linear light, one channel. Each extends to
// negative values by odd symmetry (as CSS Color 4 does), so out-of-gamut colors survive
// a round trip through an encoded space.

struct linear_transfer {
  static constexpr double to_linear(double v) noexcept { return v; }
  static constexpr double from_linear(double l) noexcept { return l; }
};

// IEC 61966-2-1 (sRGB, also Display P3): linear below 0.04045 / 0.0031308.
struct srgb_transfer {
  static constexpr double to_linear(double v) noexcept {
    const double a = fmath::fabs(v);
    const double l = a <= 0.04045 ? a / 12.92 : fmath::pow((a + 0.055) / 1.055, 2.4);
    return fmath::copysign(l, v);
  }
  static constexpr double from_linear(double l) noexcept {
    const double a = fmath::fabs(l);
    const double v = a <= 0.0031308 ? a * 12.92 : 1.055 * fmath::pow(a, 1 / 2.4) - 0.055;
    return fmath::copysign(v, l);
  }
};

// A pure power law, v = l^(1/G): Adobe RGB (1998) uses 563/256; BT.1886 displays 2.4.
template <double Gamma>
struct gamma_transfer {
  static constexpr double to_linear(double v) noexcept {
    return fmath::copysign(fmath::pow(fmath::fabs(v), Gamma), v);
  }
  static constexpr double from_linear(double l) noexcept {
    return fmath::copysign(fmath::pow(fmath::fabs(l), 1 / Gamma), l);
  }
};

// The camera OETF of ITU-R BT.709 and BT.2020: V = 4.5 L below beta, alpha L^0.45 -
// (alpha - 1) above. BT.709 prints alpha = 1.099, beta = 0.018; BT.2020 gives the exact
// alpha = 1.09929682680944, beta = 0.018053968510807 (its 10-bit system may use 709's).
// to_linear is the OETF's inverse: the scene light the camera saw, not a display's
// EOTF (that is BT.1886, gamma_transfer<2.4>).
template <double Alpha, double Beta>
struct bt709_family_transfer {
  static constexpr double to_linear(double v) noexcept {
    const double a = fmath::fabs(v);
    const double l = a < 4.5 * Beta ? a / 4.5 : fmath::pow((a + (Alpha - 1)) / Alpha, 1 / 0.45);
    return fmath::copysign(l, v);
  }
  static constexpr double from_linear(double l) noexcept {
    const double a = fmath::fabs(l);
    const double v = a < Beta ? 4.5 * a : Alpha * fmath::pow(a, 0.45) - (Alpha - 1);
    return fmath::copysign(v, l);
  }
};
using bt709_transfer = bt709_family_transfer<1.099, 0.018>;
using bt2020_transfer = bt709_family_transfer<1.09929682680944, 0.018053968510807>;

template <class F>
concept transfer_function = requires(double v) {
  { F::to_linear(v) } -> std::same_as<double>;
  { F::from_linear(v) } -> std::same_as<double>;
};

// ---------------------------------------------------------------------------------------
// RGB definitions: primaries, white and transfer. A custom RGB space is one more struct:
//   struct my_display {
//     static constexpr chromaticity red{...}, green{...}, blue{...};
//     using white = d65;
//     using transfer = gamma_transfer<2.2>;
//   };
//   using my_rgb = rgb<my_display>;

template <class D>
concept rgb_definition = requires {
  { D::red } -> std::convertible_to<chromaticity>;
  { D::green } -> std::convertible_to<chromaticity>;
  { D::blue } -> std::convertible_to<chromaticity>;
  typename D::white;
  typename D::transfer;
} && white_point<typename D::white> && transfer_function<typename D::transfer>;

// The normalized primary matrix (linear RGB -> XYZ, white at Y = 1), derived from the
// chromaticities (SMPTE RP 177): the primaries' XYZ columns scaled so that RGB (1, 1, 1)
// is the white.
template <rgb_definition D>
constexpr mat3 rgb_to_xyz_matrix() noexcept {
  const auto col = [](chromaticity p) { return vec3{p.x / p.y, 1.0, (1.0 - p.x - p.y) / p.y}; };
  const vec3 r = col(D::red), g = col(D::green), b = col(D::blue);
  const mat3 p{{{r[0], g[0], b[0]}, {r[1], g[1], b[1]}, {r[2], g[2], b[2]}}};
  const vec3 s = inverse(p) * white_xyz<typename D::white>;
  return p * diagonal(s);
}

// IEC 61966-2-1:1999 sRGB; the primaries are ITU-R BT.709's.
struct srgb_definition {
  static constexpr chromaticity red{0.64, 0.33}, green{0.30, 0.60}, blue{0.15, 0.06};
  using white = d65;
  using transfer = srgb_transfer;
};
// ITU-R BT.709-6 with its camera OETF.
struct rec709_definition {
  static constexpr chromaticity red{0.64, 0.33}, green{0.30, 0.60}, blue{0.15, 0.06};
  using white = d65;
  using transfer = bt709_transfer;
};
// Display P3 (SMPTE EG 432-1 primaries, D65, the sRGB transfer).
struct display_p3_definition {
  static constexpr chromaticity red{0.680, 0.320}, green{0.265, 0.690}, blue{0.150, 0.060};
  using white = d65;
  using transfer = srgb_transfer;
};
// ITU-R BT.2020-2 with its camera OETF.
struct rec2020_definition {
  static constexpr chromaticity red{0.708, 0.292}, green{0.170, 0.797}, blue{0.131, 0.046};
  using white = d65;
  using transfer = bt2020_transfer;
};
// Adobe RGB (1998), gamma 563/256.
struct adobe_rgb_definition {
  static constexpr chromaticity red{0.64, 0.33}, green{0.21, 0.71}, blue{0.15, 0.06};
  using white = d65;
  using transfer = gamma_transfer<563.0 / 256.0>;
};
// ACEScg (AP1 primaries, linear; Academy S-2014-004). Scene-linear: no upper bound.
struct acescg_definition {
  static constexpr chromaticity red{0.713, 0.293}, green{0.165, 0.830}, blue{0.128, 0.044};
  using white = aces_white;
  using transfer = linear_transfer;
  static constexpr double linear_max = fmath::inf;
};

// The upper end of an RGB definition's linear range: `D::linear_max` if it has one,
// otherwise what the transfer decodes the signal 1 to (10000/203 for PQ), taken as exactly
// 1 when it is within 1e-6 of it (curves with printed constants, BT.709's and HLG's,
// decode 1 to 1 +- 1e-8).
template <rgb_definition D>
constexpr double linear_max() noexcept {
  if constexpr (requires {
                  { D::linear_max } -> std::convertible_to<double>;
                }) {
    return D::linear_max;
  } else {
    const double m = D::transfer::to_linear(1.0);
    return fmath::fabs(m - 1) < 1e-6 ? 1.0 : m;
  }
}

// ---------------------------------------------------------------------------------------
// Space tags. Each has `parent` (void for a root) and either a linear step
// `to_parent_matrix` or a pair `to_parent` / `from_parent`.

enum class model { rgb, xyz, xyy, lab, lch, luv, oklab, oklch, ycbcr, internal };

template <white_point W>
struct xyz {
  using parent = void;
  using white = W;
  static constexpr model kind = model::xyz;
};

template <rgb_definition D>
struct rgb_linear {
  using parent = xyz<typename D::white>;
  using definition = D;
  static constexpr model kind = model::rgb;
  static constexpr mat3 to_parent_matrix = rgb_to_xyz_matrix<D>();
};

template <rgb_definition D>
struct rgb {
  using parent = rgb_linear<D>;
  using definition = D;
  static constexpr model kind = model::rgb;
  static constexpr vec3 to_parent(const vec3& v) noexcept {
    using F = typename D::transfer;
    return {F::to_linear(v[0]), F::to_linear(v[1]), F::to_linear(v[2])};
  }
  static constexpr vec3 from_parent(const vec3& l) noexcept {
    using F = typename D::transfer;
    return {F::from_linear(l[0]), F::from_linear(l[1]), F::from_linear(l[2])};
  }
};

template <white_point W>
struct xyy {
  using parent = xyz<W>;
  using white = W;
  static constexpr model kind = model::xyy;
  static constexpr vec3 to_parent(const vec3& v) noexcept {
    if (v[1] == 0)
      return {0, 0, 0}; // y = 0 carries no light
    return {v[0] * v[2] / v[1], v[2], (1 - v[0] - v[1]) * v[2] / v[1]};
  }
  // Black has no chromaticity; it takes the white's, as is customary. So does an
  // imaginary color with X + Y + Z = 0 but Y != 0 (its chromaticity is infinite): Y is
  // kept, X and Z are not representable in xyY and are lost.
  static constexpr vec3 from_parent(const vec3& v) noexcept {
    const double s = v[0] + v[1] + v[2];
    if (s == 0)
      return {W::xy.x, W::xy.y, v[1]};
    return {v[0] / s, v[1] / s, v[1]};
  }
};

namespace detail {
// CIE 15:2018 constants, as exact rationals (CIE 15's 0.008856 and 903.3 are their
// rounded forms).
inline constexpr double lab_epsilon = 216.0 / 24389.0;
inline constexpr double lab_kappa = 24389.0 / 27.0;

constexpr double lab_f(double t) noexcept {
  return t > lab_epsilon ? fmath::cbrt(t) : (lab_kappa * t + 16) / 116;
}
constexpr double lab_f_inverse(double f) noexcept {
  const double f3 = f * f * f;
  return f3 > lab_epsilon ? f3 : (116 * f - 16) / lab_kappa;
}

inline constexpr double degrees_per_radian = 180.0 / fmath::pi;

// Rectangular (L, a, b) <-> polar (L, C, h in degrees, [0, 360)).
constexpr vec3 to_polar(const vec3& v) noexcept {
  const double c = fmath::hypot(v[1], v[2]);
  double h = fmath::atan2(v[2], v[1]) * degrees_per_radian;
  if (h < 0)
    h += 360;
  if (h >= 360)
    h -= 360;
  return {v[0], c, h};
}
constexpr vec3 from_polar(const vec3& v) noexcept {
  const double r = v[2] / degrees_per_radian;
  return {v[0], v[1] * fmath::cos(r), v[1] * fmath::sin(r)};
}
} // namespace detail

template <white_point W>
struct lab {
  using parent = xyz<W>;
  using white = W;
  static constexpr model kind = model::lab;
  static constexpr vec3 to_parent(const vec3& v) noexcept {
    const double fy = (v[0] + 16) / 116;
    const double fx = fy + v[1] / 500;
    const double fz = fy - v[2] / 200;
    const double y =
        v[0] > detail::lab_kappa * detail::lab_epsilon ? fy * fy * fy : v[0] / detail::lab_kappa;
    const vec3& n = white_xyz<W>;
    return {detail::lab_f_inverse(fx) * n[0], y * n[1], detail::lab_f_inverse(fz) * n[2]};
  }
  static constexpr vec3 from_parent(const vec3& v) noexcept {
    const vec3& n = white_xyz<W>;
    const double fx = detail::lab_f(v[0] / n[0]);
    const double fy = detail::lab_f(v[1] / n[1]);
    const double fz = detail::lab_f(v[2] / n[2]);
    return {116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)};
  }
};

template <white_point W>
struct lch {
  using parent = lab<W>;
  using white = W;
  static constexpr model kind = model::lch;
  static constexpr vec3 to_parent(const vec3& v) noexcept { return detail::from_polar(v); }
  static constexpr vec3 from_parent(const vec3& v) noexcept { return detail::to_polar(v); }
};

template <white_point W>
struct luv {
  using parent = xyz<W>;
  using white = W;
  static constexpr model kind = model::luv;
  static constexpr double un =
      4 * white_xyz<W>[0] / (white_xyz<W>[0] + 15 * white_xyz<W>[1] + 3 * white_xyz<W>[2]);
  static constexpr double vn =
      9 * white_xyz<W>[1] / (white_xyz<W>[0] + 15 * white_xyz<W>[1] + 3 * white_xyz<W>[2]);
  static constexpr vec3 to_parent(const vec3& v) noexcept {
    if (v[0] == 0)
      return {0, 0, 0};
    const double u1 = v[1] / (13 * v[0]) + un;
    const double v1 = v[2] / (13 * v[0]) + vn;
    const double fy = (v[0] + 16) / 116;
    const double y =
        v[0] > detail::lab_kappa * detail::lab_epsilon ? fy * fy * fy : v[0] / detail::lab_kappa;
    if (v1 == 0)
      return {0, y, 0};
    return {y * 9 * u1 / (4 * v1), y, y * (12 - 3 * u1 - 20 * v1) / (4 * v1)};
  }
  static constexpr vec3 from_parent(const vec3& v) noexcept {
    const double l = 116 * detail::lab_f(v[1] / white_xyz<W>[1]) - 16;
    const double d = v[0] + 15 * v[1] + 3 * v[2];
    if (d == 0)
      return {l, 0, 0};
    const double u1 = 4 * v[0] / d, v1 = 9 * v[1] / d;
    return {l, 13 * l * (u1 - un), 13 * l * (v1 - vn)};
  }
};

using srgb = rgb<srgb_definition>;
using srgb_linear = rgb_linear<srgb_definition>;
using rec709 = rgb<rec709_definition>;
using rec709_linear = rgb_linear<rec709_definition>;
using display_p3 = rgb<display_p3_definition>;
using display_p3_linear = rgb_linear<display_p3_definition>;
using rec2020 = rgb<rec2020_definition>;
using rec2020_linear = rgb_linear<rec2020_definition>;
using adobe_rgb = rgb<adobe_rgb_definition>;
using adobe_rgb_linear = rgb_linear<adobe_rgb_definition>;
using acescg = rgb_linear<acescg_definition>;

// Oklab (B. Ottosson, 2020), defined from linear sRGB: LMS = M1 rgb, then a cube root,
// then M2. The published M1 for linear sRGB keeps Oklab's white exact for sRGB's white;
// the path to XYZ goes through linear sRGB, so other spaces reach it by one fused matrix.
namespace detail {
struct oklab_lms {
  using parent = srgb_linear;
  static constexpr model kind = model::internal;
  static constexpr mat3 to_parent_matrix =
      inverse(mat3{{{0.4122214708, 0.5363325363, 0.0514459929},
                    {0.2119034982, 0.6806995451, 0.1073969566},
                    {0.0883024619, 0.2817188376, 0.6299787005}}});
};
inline constexpr mat3 oklab_m2 = {{{0.2104542553, 0.7936177850, -0.0040720468},
                                   {1.9779984951, -2.4285922050, 0.4505937099},
                                   {0.0259040371, 0.7827717662, -0.8086757660}}};
inline constexpr mat3 oklab_m2_inverse = inverse(oklab_m2);
} // namespace detail

struct oklab {
  using parent = detail::oklab_lms;
  static constexpr model kind = model::oklab;
  static constexpr vec3 to_parent(const vec3& v) noexcept {
    const vec3 p = detail::oklab_m2_inverse * v;
    return {p[0] * p[0] * p[0], p[1] * p[1] * p[1], p[2] * p[2] * p[2]};
  }
  static constexpr vec3 from_parent(const vec3& lms) noexcept {
    return detail::oklab_m2 * vec3{fmath::cbrt(lms[0]), fmath::cbrt(lms[1]), fmath::cbrt(lms[2])};
  }
};

struct oklch {
  using parent = oklab;
  static constexpr model kind = model::oklch;
  static constexpr vec3 to_parent(const vec3& v) noexcept { return detail::from_polar(v); }
  static constexpr vec3 from_parent(const vec3& v) noexcept { return detail::to_polar(v); }
};

// ---------------------------------------------------------------------------------------
// Concepts over spaces.

template <class S>
concept linear_step = requires {
  { S::to_parent_matrix } -> std::convertible_to<mat3>;
};

template <class S>
concept color_space = requires {
  typename S::parent;
} && (std::is_void_v<typename S::parent> || linear_step<S> || requires(const vec3& v) {
                        { S::to_parent(v) } -> std::same_as<vec3>;
                        { S::from_parent(v) } -> std::same_as<vec3>;
                      });

// An RGB space (encoded or linear), whose nominal gamut is the unit cube.
template <class S>
concept rgb_space = color_space<S> && requires {
  typename S::definition;
  requires S::kind == model::rgb;
};

// The nominal range of an RGB space is [0, rgb_max<S>] per channel: 1 for encoded
// values (the signal), linear_max<D>() for linear light (above 1 for HDR, infinite for
// scene-linear ACEScg).
template <rgb_space S>
inline constexpr double rgb_max = 1.0;
template <rgb_definition D>
inline constexpr double rgb_max<rgb_linear<D>> = linear_max<D>();

// An RGB space whose nominal range is the unit cube: what unorm pixel formats store.
template <class S>
concept unit_rgb_space = rgb_space<S> && rgb_max<S> == 1.0;

// A space with a hue angle in its third coordinate.
template <class S>
concept polar_space = color_space<S> && (S::kind == model::lch || S::kind == model::oklch);

} // namespace vtr::color
