// High dynamic range: the BT.2100 transfer functions PQ (SMPTE ST 2084) and HLG
// (ARIB STD-B67), their RGB spaces and the HLG reference OOTF.
//
// Every space in this library is relative (white is 1), so an HDR space needs a
// convention for what 1 means:
//   rec2100_pq    display light; linear 1 is the HDR reference white, 203 cd/m^2
//                 (ITU-R BT.2408, as CSS Color HDR's rec2100-linear), so PQ's 10000
//                 cd/m^2 is 10000/203. pq_transfer<W> takes another reference white W.
//   rec2100_hlg   scene light; linear 1 is the camera's nominal peak (BT.2100's E in
//                 [0, 1]), like rec2020's camera OETF. Display light needs the OOTF,
//                 which depends on the display's peak: hlg_ootf / hlg_inverse_ootf map
//                 to and from rec2100_linear (PQ's display-light space).
// Converting between rec2100_hlg and a display-light space without the OOTF is a
// scene-referred conversion, as rec709 to srgb is; see the README's hazards.
#pragma once

#include <vtr/color/space.hpp>

namespace vtr::color {

// ---------------------------------------------------------------------------------------
// PQ (SMPTE ST 2084, BT.2100 Table 4), in absolute luminance.

namespace detail {
inline constexpr double pq_m1 = 2610.0 / 16384;
inline constexpr double pq_m2 = 2523.0 / 4096 * 128;
inline constexpr double pq_c1 = 3424.0 / 4096;
inline constexpr double pq_c2 = 2413.0 / 4096 * 32;
inline constexpr double pq_c3 = 2392.0 / 4096 * 32;
} // namespace detail

inline constexpr double pq_peak_nits = 10000;
inline constexpr double hdr_reference_white_nits = 203; // ITU-R BT.2408

namespace detail {
// dL/dE' at E' = 1, in cd/m^2 per unit of signal: 10000 (1 + c3) / (m1 m2 (c2 - c3))
// (there p = 1 and c2 - c3 = 1 - c1), about 95540.
inline constexpr double pq_peak_slope =
    pq_peak_nits * (1 + pq_c3) / (pq_m1 * pq_m2 * (pq_c2 - pq_c3));
} // namespace detail

// The PQ EOTF: signal E' in [0, 1] to displayed luminance in cd/m^2, [0, 10000]. Signals
// up to c1^m2 (about 7.3e-7) give 0. Outside the standard's range: odd-extended to
// negative values, and continued above 1 along its tangent at 1 (ST 2084's formula
// itself diverges at E' = 1.99 and is NaN beyond), so every finite signal decodes to a
// finite, increasing luminance and pq_inverse_eotf undoes it.
constexpr double pq_eotf(double e) noexcept {
  if (fmath::isnan(e)) // NaN propagates, as through every transfer (review M3T-18)
    return e;
  const double a = fmath::fabs(e);
  if (a > 1)
    return fmath::copysign(pq_peak_nits + detail::pq_peak_slope * (a - 1), e);
  const double p = fmath::pow(a, 1 / detail::pq_m2);
  const double num = p - detail::pq_c1;
  const double y =
      num > 0 ? fmath::pow(num / (detail::pq_c2 - detail::pq_c3 * p), 1 / detail::pq_m1) : 0;
  return fmath::copysign(pq_peak_nits * y, e);
}

// Its inverse: luminance in cd/m^2 to E'. 0 gives c1^m2, not 0 (as ST 2084 defines);
// above 10000 cd/m^2, the tangent continued (see pq_eotf).
constexpr double pq_inverse_eotf(double nits) noexcept {
  const double a = fmath::fabs(nits);
  if (a > pq_peak_nits)
    return fmath::copysign(1 + (a - pq_peak_nits) / detail::pq_peak_slope, nits);
  const double y = fmath::pow(a / pq_peak_nits, detail::pq_m1);
  const double e =
      fmath::pow((detail::pq_c1 + detail::pq_c2 * y) / (1 + detail::pq_c3 * y), detail::pq_m2);
  return fmath::copysign(e, nits);
}

// PQ as a transfer function of a relative space: linear 1 is WhiteNits cd/m^2.
template <double WhiteNits = hdr_reference_white_nits>
  requires(WhiteNits > 0)
struct pq_transfer {
  static constexpr double to_linear(double v) noexcept { return pq_eotf(v) / WhiteNits; }
  static constexpr double from_linear(double l) noexcept { return pq_inverse_eotf(l * WhiteNits); }
};

// ---------------------------------------------------------------------------------------
// HLG (ARIB STD-B67, BT.2100 Table 5): the OETF on scene light E in [0, 1].

namespace detail {
inline constexpr double hlg_a = 0.17883277;
inline constexpr double hlg_b = 1 - 4 * hlg_a;                       // 0.28466892
inline constexpr double hlg_c = 0.5 - hlg_a * fmath::log(4 * hlg_a); // 0.55991073
} // namespace detail

struct hlg_transfer {
  static constexpr double to_linear(double v) noexcept {
    const double a = fmath::fabs(v);
    const double l = a <= 0.5
                         ? a * a / 3
                         : (fmath::exp((a - detail::hlg_c) / detail::hlg_a) + detail::hlg_b) / 12;
    return fmath::copysign(l, v);
  }
  static constexpr double from_linear(double l) noexcept {
    const double a = fmath::fabs(l);
    const double v = a <= 1.0 / 12
                         ? fmath::sqrt(3 * a)
                         : detail::hlg_a * fmath::log(12 * a - detail::hlg_b) + detail::hlg_c;
    return fmath::copysign(v, l);
  }
};

// ---------------------------------------------------------------------------------------
// BT.2100 spaces: BT.2020 primaries, D65.

struct rec2100_pq_definition {
  static constexpr chromaticity red{0.708, 0.292}, green{0.170, 0.797}, blue{0.131, 0.046};
  using white = d65;
  using transfer = pq_transfer<>;
};
struct rec2100_hlg_definition {
  static constexpr chromaticity red{0.708, 0.292}, green{0.170, 0.797}, blue{0.131, 0.046};
  using white = d65;
  using transfer = hlg_transfer;
};

using rec2100_pq = rgb<rec2100_pq_definition>;
using rec2100_linear = rgb_linear<rec2100_pq_definition>; // display light, 1 = 203 cd/m^2
using rec2100_hlg = rgb<rec2100_hlg_definition>;
using rec2100_hlg_scene = rgb_linear<rec2100_hlg_definition>; // scene light, 1 = peak

// ---------------------------------------------------------------------------------------
// The HLG reference OOTF (BT.2100 Table 5, black level 0): scene light to the light a
// display of nominal peak luminance peak_nits shows,
//   F_D = peak Y_S^(gamma - 1) E,  Y_S = 0.2627 R + 0.6780 G + 0.0593 B,
// per channel, with the system gamma of hlg_system_gamma. The result is in
// rec2100_linear (1 = 203 cd/m^2), so convert<rec2100_pq> after it transcodes HLG to PQ.
// A negative Y_S (out of gamut) is taken by magnitude.

// gamma = 1.2 + 0.42 log10(Lw / 1000) (BT.2100 note 5f, for peaks of 400 to 2000 cd/m^2),
// and BT.2390's extension 1.2 * 1.111^log2(Lw / 1000) outside that range. A peak that is
// not positive (or NaN) has no gamma: NaN, and the OOTFs below give NaN colors for it.
constexpr double hlg_system_gamma(double peak_nits) noexcept {
  if (!(peak_nits > 0) || fmath::isinf(peak_nits))
    return fmath::nan;
  if (peak_nits >= 400 && peak_nits <= 2000)
    return 1.2 + 0.42 * fmath::log(peak_nits / 1000) / fmath::log(10.0);
  return 1.2 * fmath::exp(fmath::log(1.111) * fmath::log(peak_nits / 1000) / fmath::ln2);
}

namespace detail {
constexpr double hlg_scene_luminance(const vec3& e) noexcept {
  return fmath::fabs(0.2627 * e[0] + 0.6780 * e[1] + 0.0593 * e[2]);
}
} // namespace detail

template <class T>
[[nodiscard]] constexpr color<rec2100_linear, T> hlg_ootf(const color<rec2100_hlg_scene, T>& c,
                                                          double peak_nits = 1000) noexcept {
  const vec3 e{c[0], c[1], c[2]};
  const double ys = detail::hlg_scene_luminance(e);
  const double g = hlg_system_gamma(peak_nits);
  // A NaN component makes Y_S NaN, and with it every component (review M3T-18).
  const double k = fmath::isnan(g)    ? g
                   : fmath::isnan(ys) ? ys
                   : ys > 0           ? peak_nits * fmath::pow(ys, g - 1) / hdr_reference_white_nits
                                      : 0;
  return {{static_cast<T>(k * e[0]), static_cast<T>(k * e[1]), static_cast<T>(k * e[2])}};
}

// The inverse: display light (rec2100_linear) back to HLG scene light for the same peak.
template <class T>
[[nodiscard]] constexpr color<rec2100_hlg_scene, T>
hlg_inverse_ootf(const color<rec2100_linear, T>& c, double peak_nits = 1000) noexcept {
  const vec3 f{c[0] * hdr_reference_white_nits / peak_nits,
               c[1] * hdr_reference_white_nits / peak_nits,
               c[2] * hdr_reference_white_nits / peak_nits};
  const double yd = detail::hlg_scene_luminance(f); // Y_D / peak = Y_S^gamma
  const double g = hlg_system_gamma(peak_nits);
  const double k = fmath::isnan(g)    ? g
                   : fmath::isnan(yd) ? yd
                   : yd > 0           ? fmath::pow(yd, (1 - g) / g)
                                      : 0; // 1 / Y_S^(g - 1)
  return {{static_cast<T>(k * f[0]), static_cast<T>(k * f[1]), static_cast<T>(k * f[2])}};
}

} // namespace vtr::color
