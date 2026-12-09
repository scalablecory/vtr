// Packed pixel formats and quantization (decision 0033). A format is storage, not a
// space: the same rgb<D> values can be stored as r5g6b5 or r10g10b10a2, and which space
// the integers mean is whatever the caller encodes and decodes them as. Quantizing is
// lossy and always explicit.
//
// Formats are little-endian words: channel bits and shifts give each channel's place in
// the word, and store/load write and read its bytes least significant first, whatever
// the host's byte order. So r8g8b8a8 is the bytes r, g, b, a in memory, and b8g8r8x8 is
// b, g, r, x, the layout of UEFI GOP's PixelBlueGreenRedReserved8BitPerColor.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

#include <vtr/color/space.hpp>

namespace vtr::color {

struct channel {
  unsigned bits;
  unsigned shift;
};

template <unsigned Bytes, channel R, channel G, channel B, channel A = channel{0, 0}>
  requires(Bytes >= 1 && Bytes <= 4 && R.bits >= 1 && R.bits <= 16 && G.bits >= 1 && G.bits <= 16 &&
           B.bits >= 1 && B.bits <= 16 && A.bits <= 16 && R.shift + R.bits <= 8 * Bytes &&
           G.shift + G.bits <= 8 * Bytes && B.shift + B.bits <= 8 * Bytes &&
           A.shift + A.bits <= 8 * Bytes)
struct packed_format {
  static constexpr unsigned bytes = Bytes;
  using word = std::conditional_t<(Bytes <= 2), std::uint16_t, std::uint32_t>;
  static constexpr channel red = R, green = G, blue = B, alpha = A;
};

using r5g6b5 = packed_format<2, channel{5, 11}, channel{6, 5}, channel{5, 0}>;
using r8g8b8 = packed_format<3, channel{8, 0}, channel{8, 8}, channel{8, 16}>;
using r8g8b8a8 = packed_format<4, channel{8, 0}, channel{8, 8}, channel{8, 16}, channel{8, 24}>;
using b8g8r8a8 = packed_format<4, channel{8, 16}, channel{8, 8}, channel{8, 0}, channel{8, 24}>;
using b8g8r8x8 = packed_format<4, channel{8, 16}, channel{8, 8}, channel{8, 0}>;
using r10g10b10a2 =
    packed_format<4, channel{10, 0}, channel{10, 10}, channel{10, 20}, channel{2, 30}>;

template <class F>
concept pixel_format = requires {
  { F::bytes } -> std::convertible_to<unsigned>;
  typename F::word;
  { F::red } -> std::convertible_to<channel>;
  { F::alpha } -> std::convertible_to<channel>;
};

namespace detail {
// The largest unorm code of `bits` bits, 1 to 32 (0 bits: 0; more than 32: 32).
constexpr std::uint32_t unorm_max(unsigned bits) noexcept {
  return bits >= 32 ? ~std::uint32_t{0} : (std::uint32_t{1} << bits) - 1;
}
} // namespace detail

// v in [0, 1] to an unsigned normalized integer of `bits` bits (1 to 32): round to
// nearest, ties to even; below 0 and NaN give 0, above 1 the maximum. 0 bits give 0.
constexpr std::uint32_t quantize_unorm(double v, unsigned bits) noexcept {
  const std::uint32_t max = detail::unorm_max(bits);
  if (max == 0 || !(v > 0))
    return 0;
  if (v >= 1)
    return max;
  const double x = v * max;
  std::uint32_t n = static_cast<std::uint32_t>(x);
  const double frac = x - n;
  if (frac > 0.5 || (frac == 0.5 && (n & 1)))
    ++n;
  return n;
}

// q / (2^bits - 1); 0 bits give 0.
constexpr double dequantize_unorm(std::uint32_t q, unsigned bits) noexcept {
  const std::uint32_t max = detail::unorm_max(bits);
  return max == 0 ? 0.0 : static_cast<double>(q) / static_cast<double>(max);
}

// Quantizes an RGB color (and an alpha, ignored by formats without one) into a word.
// Bits outside every channel (the x of b8g8r8x8) are zero. Only spaces whose nominal
// range is the unit cube (unit_rgb_space): storing rec2100_linear or acescg as unorm
// would cut every highlight; encode those to a signal (rec2100_pq) first.
template <pixel_format F, unit_rgb_space S, class T>
[[nodiscard]] constexpr typename F::word encode(const color<S, T>& c, T alpha = T{1}) noexcept {
  std::uint32_t w = (quantize_unorm(c[0], F::red.bits) << F::red.shift) |
                    (quantize_unorm(c[1], F::green.bits) << F::green.shift) |
                    (quantize_unorm(c[2], F::blue.bits) << F::blue.shift);
  if constexpr (F::alpha.bits > 0)
    w |= quantize_unorm(alpha, F::alpha.bits) << F::alpha.shift;
  return static_cast<typename F::word>(w);
}

template <pixel_format F, unit_rgb_space S, class T = float>
[[nodiscard]] constexpr color<S, T> decode(typename F::word w) noexcept {
  const auto get = [w](channel ch) {
    return static_cast<T>(dequantize_unorm(
        (std::uint32_t{w} >> ch.shift) & ((std::uint32_t{1} << ch.bits) - 1), ch.bits));
  };
  return {{get(F::red), get(F::green), get(F::blue)}};
}

// The alpha of a word; 1 for formats without one.
template <pixel_format F, class T = float>
[[nodiscard]] constexpr T decode_alpha(typename F::word w) noexcept {
  if constexpr (F::alpha.bits == 0)
    return T{1};
  else
    return static_cast<T>(dequantize_unorm((std::uint32_t{w} >> F::alpha.shift) &
                                               ((std::uint32_t{1} << F::alpha.bits) - 1),
                                           F::alpha.bits));
}

template <pixel_format F>
constexpr void store(typename F::word w, std::span<std::byte, F::bytes> out) noexcept {
  for (unsigned i = 0; i < F::bytes; ++i)
    out[i] = static_cast<std::byte>((std::uint32_t{w} >> (8 * i)) & 0xff);
}

template <pixel_format F>
[[nodiscard]] constexpr typename F::word load(std::span<const std::byte, F::bytes> in) noexcept {
  std::uint32_t w = 0;
  for (unsigned i = 0; i < F::bytes; ++i)
    w |= std::uint32_t{std::to_integer<std::uint8_t>(in[i])} << (8 * i);
  return static_cast<typename F::word>(w);
}

// Encodes a row of colors into `out` (F::bytes per pixel, no padding). Returns false,
// writing nothing, when out is too short.
template <pixel_format F, unit_rgb_space S, class T>
constexpr bool encode_row(std::span<const color<S, T>> in, std::span<std::byte> out,
                          T alpha = T{1}) noexcept {
  if (out.size() / F::bytes < in.size())
    return false;
  for (std::size_t i = 0; i < in.size(); ++i)
    store<F>(encode<F>(in[i], alpha), out.subspan(i * F::bytes).template first<F::bytes>());
  return true;
}

// Decodes a row of pixels into `out`. Returns false, writing nothing, when out has fewer
// elements than `in` has whole pixels; a partial pixel at the end of `in` is ignored.
template <pixel_format F, unit_rgb_space S, class T>
constexpr bool decode_row(std::span<const std::byte> in, std::span<color<S, T>> out) noexcept {
  const std::size_t n = in.size() / F::bytes;
  if (out.size() < n)
    return false;
  for (std::size_t i = 0; i < n; ++i)
    out[i] = decode<F, S, T>(load<F>(in.subspan(i * F::bytes).template first<F::bytes>()));
  return true;
}

} // namespace vtr::color
