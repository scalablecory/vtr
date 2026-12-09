// Video signals: Y'CbCr and integer code values (ITU-R BT.601, BT.709, BT.2020, BT.2100;
// IEC 61966-2-1 Amendment 1 for sYCC).
//
// ycbcr<Rgb, K> is a space whose parent is the encoded R'G'B' space Rgb, connected by one
// matrix built from the luma coefficients K:
//   Y' = Kr R' + Kg G' + Kb B'   (Kg = 1 - Kr - Kb)
//   Cb = (B' - Y') / (2 (1 - Kb))
//   Cr = (R' - Y') / (2 (1 - Kr))
// with Y' nominally in [0, 1] and Cb, Cr in [-0.5, 0.5]. It is non-constant-luminance
// Y'CbCr (BT.2020's NCL, the only form BT.601 and BT.709 have). As for every space, values
// outside the nominal range are kept.
//
// Integer code values are storage, like the packed formats of format.hpp: quantize_signal
// and dequantize_signal map a Y'CbCr or R'G'B' color to and from n-bit codes in narrow
// ("video", 16-235 at 8 bits) or full range. Chroma subsampling and siting are not handled
// here: these are 4:4:4 samples.
#pragma once

#include <array>
#include <cstdint>
#include <type_traits>

#include <vtr/color/space.hpp>

namespace vtr::color {

// ---------------------------------------------------------------------------------------
// Luma coefficients: any type with `static constexpr double kr, kb`. The standards print
// them rounded, and interoperable signals use the printed values; luma_from_primaries<D>
// derives the exact ones from an RGB definition's primaries and white instead.

template <class K>
concept luma_coefficients = requires {
  { K::kr } -> std::convertible_to<double>;
  { K::kb } -> std::convertible_to<double>;
};

// ITU-R BT.601-7 (also JPEG/JFIF and sYCC).
struct bt601_luma {
  static constexpr double kr = 0.299, kb = 0.114;
};
// ITU-R BT.709-6, item 3.2.
struct bt709_luma {
  static constexpr double kr = 0.2126, kb = 0.0722;
};
// ITU-R BT.2020-2 Table 4 (and BT.2100 Table 6 for Y'CbCr).
struct bt2020_luma {
  static constexpr double kr = 0.2627, kb = 0.0593;
};

// Kr and Kb as the Y row of D's primary matrix (SMPTE RP 177).
template <rgb_definition D>
struct luma_from_primaries {
  static constexpr double kr = rgb_to_xyz_matrix<D>().m[1][0];
  static constexpr double kb = rgb_to_xyz_matrix<D>().m[1][2];
};

// ---------------------------------------------------------------------------------------
// R'G'B' definitions for standard-definition video. Both use the BT.709 camera OETF
// (SMPTE 170M and BT.1700 give the same curve).

// 625-line systems (EBU Tech 3213; ITU-R BT.470-6 and BT.1700 "PAL").
struct bt601_625_definition {
  static constexpr chromaticity red{0.64, 0.33}, green{0.29, 0.60}, blue{0.15, 0.06};
  using white = d65;
  using transfer = bt709_transfer;
};
// 525-line systems (SMPTE 170M, "SMPTE C").
struct bt601_525_definition {
  static constexpr chromaticity red{0.630, 0.340}, green{0.310, 0.595}, blue{0.155, 0.070};
  using white = d65;
  using transfer = bt709_transfer;
};

using bt601_625 = rgb<bt601_625_definition>;
using bt601_525 = rgb<bt601_525_definition>;

// Display-referred HD and UHD SDR: the same R'G'B' signal decoded by the reference
// display EOTF of ITU-R BT.1886 (L = V^2.4, black at 0) instead of the camera OETF's
// inverse. rec709 and rec2020 give the light the camera saw; these give the light a
// studio display shows, which is what to convert from to show video on another display
// (BT.709's end-to-end gamma of about 1.2 is in the difference).
struct rec709_display_definition {
  static constexpr chromaticity red{0.64, 0.33}, green{0.30, 0.60}, blue{0.15, 0.06};
  using white = d65;
  using transfer = gamma_transfer<2.4>;
};
struct rec2020_display_definition {
  static constexpr chromaticity red{0.708, 0.292}, green{0.170, 0.797}, blue{0.131, 0.046};
  using white = d65;
  using transfer = gamma_transfer<2.4>;
};
using rec709_display = rgb<rec709_display_definition>;
using rec2020_display = rgb<rec2020_display_definition>;

// ---------------------------------------------------------------------------------------
// The space.

namespace detail {
template <class S>
inline constexpr bool is_encoded_rgb = false;
template <rgb_definition D>
inline constexpr bool is_encoded_rgb<rgb<D>> = true;

// R'G'B' -> Y'CbCr.
template <luma_coefficients K>
constexpr mat3 ycbcr_matrix() noexcept {
  const double kr = K::kr, kb = K::kb, kg = 1 - kr - kb;
  const double sb = 2 * (1 - kb), sr = 2 * (1 - kr);
  return {{{kr, kg, kb}, {-kr / sb, -kg / sb, (1 - kb) / sb}, {(1 - kr) / sr, -kg / sr, -kb / sr}}};
}
} // namespace detail

template <class Rgb, luma_coefficients K>
  requires detail::is_encoded_rgb<Rgb>
struct ycbcr {
  using parent = Rgb;
  using coefficients = K;
  static constexpr model kind = model::ycbcr;
  static constexpr mat3 to_parent_matrix = inverse(detail::ycbcr_matrix<K>());
};

using ycbcr_bt601_625 = ycbcr<bt601_625, bt601_luma>;
using ycbcr_bt601_525 = ycbcr<bt601_525, bt601_luma>;
using ycbcr_bt709 = ycbcr<rec709, bt709_luma>;
using ycbcr_bt2020 = ycbcr<rec2020, bt2020_luma>;
// The same signals, display-referred (BT.1886): the path for showing video.
using ycbcr_bt709_display = ycbcr<rec709_display, bt709_luma>;
using ycbcr_bt2020_display = ycbcr<rec2020_display, bt2020_luma>;
// sYCC (IEC 61966-2-1 Amendment 1) and JPEG/JFIF: sRGB with BT.601's coefficients, full
// range.
using sycc = ycbcr<srgb, bt601_luma>;

template <class S>
concept ycbcr_space = color_space<S> && S::kind == model::ycbcr;

// A space whose values are a video signal: Y'CbCr or encoded R'G'B'.
template <class S>
concept signal_space = ycbcr_space<S> || detail::is_encoded_rgb<S>;

// ---------------------------------------------------------------------------------------
// Integer code values (BT.709 item 4.6, BT.2020 Table 5, BT.2100 Table 9).
//   narrow: D = round((219 E' + 16) 2^(n-8)),  chroma round((224 E' + 128) 2^(n-8))
//   full:   D = round((2^n - 1) E'),            chroma round((2^n - 1) E' + 2^(n-1))
// Rounding is half up (the standards' Round on these non-negative values). Codes are
// clipped to the range the signal may carry: narrow range excludes the timing reference
// codes, 0 to 2^(n-8) - 1 and 2^n - 2^(n-8) to 2^n - 1 (so 1 to 254 at 8 bits), but keeps
// the footroom and headroom around 16-235; full range is 0 to 2^n - 1. NaN gives the code
// of E' = 0 (black, or zero chroma).

enum class signal_range { narrow, full };

template <unsigned Bits>
concept signal_bits = Bits >= 8 && Bits <= 16;

namespace detail {
template <unsigned Bits, signal_range R, bool Chroma>
constexpr std::uint16_t quantize_signal_channel(double e) noexcept {
  constexpr double max = static_cast<double>((std::uint32_t{1} << Bits) - 1);
  constexpr double scale = static_cast<double>(std::uint32_t{1} << (Bits - 8));
  constexpr double lo = R == signal_range::narrow ? scale : 0;
  constexpr double hi = R == signal_range::narrow ? max - scale : max;
  if (e != e)
    e = 0;
  double x;
  if constexpr (R == signal_range::narrow)
    x = ((Chroma ? 224 : 219) * e + (Chroma ? 128 : 16)) * scale;
  else
    x = max * e + (Chroma ? (max + 1) / 2 : 0);
  if (!(x > lo))
    return static_cast<std::uint16_t>(lo);
  if (x >= hi)
    return static_cast<std::uint16_t>(hi);
  auto n = static_cast<std::uint32_t>(x);
  if (x - n >= 0.5)
    ++n;
  return static_cast<std::uint16_t>(n);
}

template <unsigned Bits, signal_range R, bool Chroma>
constexpr double dequantize_signal_channel(std::uint16_t d) noexcept {
  constexpr double max = static_cast<double>((std::uint32_t{1} << Bits) - 1);
  constexpr double scale = static_cast<double>(std::uint32_t{1} << (Bits - 8));
  if constexpr (R == signal_range::narrow)
    return (d / scale - (Chroma ? 128 : 16)) / (Chroma ? 224 : 219);
  else
    return (d - (Chroma ? (max + 1) / 2 : 0)) / max;
}
} // namespace detail

// Y'CbCr or R'G'B' to n-bit codes, in channel order (Y', Cb, Cr or R', G', B').
template <unsigned Bits, signal_range R, signal_space S, class T>
  requires signal_bits<Bits>
[[nodiscard]] constexpr std::array<std::uint16_t, 3>
quantize_signal(const color<S, T>& c) noexcept {
  constexpr bool chroma = ycbcr_space<S>;
  return {detail::quantize_signal_channel<Bits, R, false>(c[0]),
          detail::quantize_signal_channel<Bits, R, chroma>(c[1]),
          detail::quantize_signal_channel<Bits, R, chroma>(c[2])};
}

// n-bit codes back to values. Codes outside the nominal range (footroom, headroom,
// out-of-range input) give values outside it; nothing is clipped. Codes wider than Bits
// are taken as they are.
template <unsigned Bits, signal_range R, signal_space S, class T = float>
  requires signal_bits<Bits>
[[nodiscard]] constexpr color<S, T>
dequantize_signal(const std::array<std::uint16_t, 3>& d) noexcept {
  constexpr bool chroma = ycbcr_space<S>;
  return {{static_cast<T>(detail::dequantize_signal_channel<Bits, R, false>(d[0])),
           static_cast<T>(detail::dequantize_signal_channel<Bits, R, chroma>(d[1])),
           static_cast<T>(detail::dequantize_signal_channel<Bits, R, chroma>(d[2]))}};
}

} // namespace vtr::color
