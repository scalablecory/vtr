// Color differences (decision 0033). Each takes two colors of the space its formula is
// defined on, so a difference of encoded RGB values, or of Lab values under two whites,
// does not compile. The results of different formulas are different quantities: they are
// plain doubles, but not interchangeable.
#pragma once

#include <vtr/color/space.hpp>

namespace vtr::color {

// CIE 1976: Euclidean distance in CIELAB.
template <white_point W, class T>
[[nodiscard]] constexpr double delta_e_76(const color<lab<W>, T>& x,
                                          const color<lab<W>, T>& y) noexcept {
  const double dl = double{x[0]} - y[0], da = double{x[1]} - y[1], db = double{x[2]} - y[2];
  return fmath::sqrt(dl * dl + da * da + db * db);
}

// CIE 1994. Not symmetric: `reference` is the standard, `sample` the trial.
struct cie94_weights {
  double kl, k1, k2;
};
inline constexpr cie94_weights graphic_arts{1.0, 0.045, 0.015};
inline constexpr cie94_weights textiles{2.0, 0.048, 0.014};

template <white_point W, class T>
[[nodiscard]] constexpr double delta_e_94(const color<lab<W>, T>& reference,
                                          const color<lab<W>, T>& sample,
                                          cie94_weights k = graphic_arts) noexcept {
  const double c1 = fmath::hypot(reference[1], reference[2]);
  const double c2 = fmath::hypot(sample[1], sample[2]);
  const double dl = double{reference[0]} - sample[0];
  const double dc = c1 - c2;
  const double da = double{reference[1]} - sample[1], db = double{reference[2]} - sample[2];
  double dh2 = da * da + db * db - dc * dc; // can round below zero
  if (dh2 < 0)
    dh2 = 0;
  const double sc = 1 + k.k1 * c1, sh = 1 + k.k2 * c1;
  const double tl = dl / k.kl, tc = dc / sc;
  return fmath::sqrt(tl * tl + tc * tc + dh2 / (sh * sh));
}

// CIEDE2000 (CIE 142-2001, ISO/CIE 11664-6), following Sharma, Wu and Dalal (2005)
// including their notes on hue at zero chroma. Symmetric.
struct ciede2000_weights {
  double kl = 1, kc = 1, kh = 1;
};

template <white_point W, class T>
[[nodiscard]] constexpr double delta_e_2000(const color<lab<W>, T>& x, const color<lab<W>, T>& y,
                                            ciede2000_weights k = {}) noexcept {
  constexpr double deg = fmath::pi / 180;
  constexpr double p25_7 = 6103515625.0; // 25^7
  const double l1 = x[0], a1 = x[1], b1 = x[2];
  const double l2 = y[0], a2 = y[1], b2 = y[2];
  const double cbar = (fmath::hypot(a1, b1) + fmath::hypot(a2, b2)) / 2;
  const double cbar7 = cbar * cbar * cbar * cbar * cbar * cbar * cbar;
  const double g = 0.5 * (1 - fmath::sqrt(cbar7 / (cbar7 + p25_7)));
  const double a1p = (1 + g) * a1, a2p = (1 + g) * a2;
  const double c1p = fmath::hypot(a1p, b1), c2p = fmath::hypot(a2p, b2);
  const auto hue = [](double b, double a) {
    if (a == 0 && b == 0)
      return 0.0;
    double h = fmath::atan2(b, a) / (fmath::pi / 180);
    return h < 0 ? h + 360 : h;
  };
  const double h1p = hue(b1, a1p), h2p = hue(b2, a2p);
  const double dlp = l2 - l1;
  const double dcp = c2p - c1p;
  const bool achromatic = c1p * c2p == 0;
  double dhp = 0;
  if (!achromatic) {
    dhp = h2p - h1p;
    if (dhp > 180)
      dhp -= 360;
    else if (dhp < -180)
      dhp += 360;
  }
  const double dHp = 2 * fmath::sqrt(c1p * c2p) * fmath::sin(dhp / 2 * deg);
  const double lbar = (l1 + l2) / 2;
  const double cbarp = (c1p + c2p) / 2;
  double hbarp = h1p + h2p;
  if (!achromatic) {
    if (fmath::fabs(h1p - h2p) <= 180)
      hbarp /= 2;
    else
      hbarp = hbarp < 360 ? (hbarp + 360) / 2 : (hbarp - 360) / 2;
  }
  const double t = 1 - 0.17 * fmath::cos((hbarp - 30) * deg) + 0.24 * fmath::cos(2 * hbarp * deg) +
                   0.32 * fmath::cos((3 * hbarp + 6) * deg) -
                   0.20 * fmath::cos((4 * hbarp - 63) * deg);
  const double q = (hbarp - 275) / 25;
  const double dtheta = 30 * fmath::exp(-q * q);
  const double cbarp7 = cbarp * cbarp * cbarp * cbarp * cbarp * cbarp * cbarp;
  const double rc = 2 * fmath::sqrt(cbarp7 / (cbarp7 + p25_7));
  const double l50 = (lbar - 50) * (lbar - 50);
  const double sl = 1 + 0.015 * l50 / fmath::sqrt(20 + l50);
  const double sc = 1 + 0.045 * cbarp;
  const double sh = 1 + 0.015 * cbarp * t;
  const double rt = -fmath::sin(2 * dtheta * deg) * rc;
  const double tl = dlp / (k.kl * sl), tc = dcp / (k.kc * sc), th = dHp / (k.kh * sh);
  const double sum = tl * tl + tc * tc + th * th + rt * tc * th;
  return fmath::sqrt(sum < 0 ? 0 : sum);
}

// Euclidean distance in Oklab (CSS Color 4's deltaEOK; L from 0 to 1, so a just
// noticeable difference is about 0.02).
template <class T>
[[nodiscard]] constexpr double delta_e_ok(const color<oklab, T>& x,
                                          const color<oklab, T>& y) noexcept {
  const double dl = double{x[0]} - y[0], da = double{x[1]} - y[1], db = double{x[2]} - y[2];
  return fmath::sqrt(dl * dl + da * da + db * db);
}

} // namespace vtr::color
