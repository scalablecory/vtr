// qr's encode (vtr/qr/qr.hpp): the bit stream, the codewords and the symbol, in the order
// of qr.hpp's header comment.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/panic.hpp>
#include <vtr/qr/detail/patterns.hpp>
#include <vtr/qr/detail/reed_solomon.hpp>
#include <vtr/qr/detail/tables.hpp>

namespace vtr::qr {
namespace detail {

constexpr std::size_t level_index(ecc level) noexcept { return static_cast<std::size_t>(level); }

// The data codewords of `version` at `level`: the codewords less the error correction's.
constexpr int data_codewords(int version, ecc level) noexcept {
  const auto row = static_cast<std::size_t>(version - 1);
  const std::size_t e = level_index(level);
  return raw_codewords(version) - ecc_per_block[e][row] * blocks[e][row];
}

// The byte mode's character count indicator's bits at `version` (Table 3).
constexpr int count_bits(int version) noexcept { return version <= 9 ? 8 : 16; }

// Bits written from the most significant into zeroed bytes.
struct bit_writer {
  std::span<std::uint8_t> out;
  std::size_t bits = 0;

  constexpr void put(unsigned value, int count) noexcept {
    for (int k = count - 1; k >= 0; --k) {
      if (((value >> k) & 1u) != 0)
        out[bits / 8] = static_cast<std::uint8_t>(out[bits / 8] | (0x80u >> (bits % 8)));
      ++bits;
    }
  }
};

// The error correction codewords of each block of `data` (`version` at `level`) after the
// data, both interleaved block by block (7.6), into `out` (raw_codewords(version) long):
// the first blocks are the short ones, one data codeword shorter than the rest.
constexpr void interleave(int version, ecc level, std::span<const std::uint8_t> data,
                          std::span<std::uint8_t> out) noexcept {
  const auto row = static_cast<std::size_t>(version - 1);
  const std::size_t count = blocks[level_index(level)][row];
  const std::size_t ecc_len = ecc_per_block[level_index(level)][row];
  const auto raw = static_cast<std::size_t>(raw_codewords(version));
  const std::size_t short_count = count - raw % count;
  const std::size_t short_data = raw / count - ecc_len;
  const std::array<std::uint8_t, max_block_ecc> divisor = generator(ecc_len);
  std::size_t taken = 0;
  for (std::size_t j = 0; j < count; ++j) {
    const std::size_t length = short_data + (j < short_count ? 0 : 1);
    const std::span<const std::uint8_t> block = data.subspan(taken, length);
    for (std::size_t k = 0; k < length; ++k)
      out[k < short_data ? k * count + j : short_data * count + (j - short_count)] = block[k];
    std::array<std::uint8_t, max_block_ecc> ec{};
    remainder(block, divisor, std::span<std::uint8_t>(ec).first(ecc_len));
    for (std::size_t k = 0; k < ecc_len; ++k)
      out[data.size() + k * count + j] = ec[k];
    taken += length;
  }
}

// The masks of Table 10 that invert the module at column x, row y: bit m for mask m.
constexpr std::uint8_t masks_at(int x, int y) noexcept {
  const int xy = x * y;
  return static_cast<std::uint8_t>(
      ((x + y) % 2 == 0 ? 1 : 0) | (y % 2 == 0 ? 2 : 0) | (x % 3 == 0 ? 4 : 0) |
      ((x + y) % 3 == 0 ? 8 : 0) | ((x / 3 + y / 2) % 2 == 0 ? 16 : 0) |
      (xy % 2 + xy % 3 == 0 ? 32 : 0) | ((xy % 2 + xy % 3) % 2 == 0 ? 64 : 0) |
      (((x + y) % 2 + xy % 3) % 2 == 0 ? 128 : 0));
}

// A function map that draw_format writes to and nothing reads.
struct no_map {
  static constexpr void set(int /*x*/, int /*y*/, bool /*on*/) noexcept {}
};

// The mask with the lowest penalty for `out` as placed, ties to the lower number (7.8.3):
// each mask applied to the modules that are not function modules (`function`), its format
// information drawn in, scored. Two forms that choose the same (qr_vectors_test compares
// them): on `out` itself, the mask removed again after each (the next format information
// replaces this one's), for run time; and on planes (penalty.hpp), three of them, for a
// constant expression, where the steps cost more than the stack does.
template <class Symbol>
constexpr int choose_mask_in_place(Symbol& out, const Symbol& function, unsigned level) noexcept {
  int best = 0;
  int best_score = 0;
  for (int mask = 0; mask < 8; ++mask) {
    apply_mask(out, function, mask);
    no_map ignored;
    draw_format(out, ignored, level, mask);
    const int score = penalty(out);
    apply_mask(out, function, mask);
    if (mask == 0 || score < best_score) {
      best = mask;
      best_score = score;
    }
  }
  return best;
}

template <class Symbol>
constexpr int choose_mask_on_planes(const Symbol& out, const Symbol& function,
                                    unsigned level) noexcept {
  const plane<Symbol::max_size> placed = unpack(out);
  // Each module's masks, none for a function module: one pass, then a statement a module
  // for each mask.
  plane<Symbol::max_size> inverted;
  inverted.side = placed.side;
  for (int y = 0; y < placed.side; ++y)
    for (int x = 0; x < placed.side; ++x)
      inverted.cells[static_cast<std::size_t>(y * placed.side + x)] =
          function.dark(x, y) ? 0 : masks_at(x, y);
  plane<Symbol::max_size> p = placed;
  const auto count = static_cast<std::size_t>(placed.side * placed.side);
  no_map ignored;
  int best = 0;
  int best_score = 0;
  for (int mask = 0; mask < 8; ++mask) {
    for (std::size_t k = 0; k < count; ++k)
      p.cells[k] = static_cast<std::uint8_t>(placed.cells[k] ^ ((inverted.cells[k] >> mask) & 1));
    draw_format(p, ignored, level, mask);
    const int score = penalty(p);
    best = mask == 0 || score < best_score ? mask : best;
    best_score = mask == best ? score : best_score;
  }
  return best;
}

template <class Symbol>
constexpr int choose_mask(Symbol& out, const Symbol& function, unsigned level) noexcept {
  if consteval {
    return choose_mask_on_planes(out, function, level);
  } else {
    return choose_mask_in_place(out, function, level);
  }
}

// encode over any bytes, `at(k)` giving the k-th of `size`.
template <int MaxVersion, class At>
constexpr std::optional<symbol<MaxVersion>> encode_bytes(At at, std::size_t size,
                                                         options opts) noexcept {
  VTR_ASSERT(opts.valid() && opts.min_version <= MaxVersion);
  int version = opts.min_version;
  while (version <= MaxVersion && byte_capacity(version, opts.level) < size)
    ++version;
  if (version > MaxVersion)
    return std::nullopt;
  std::array<std::uint8_t, static_cast<std::size_t>(data_codewords(MaxVersion, ecc::low))> data{};
  const auto data_count = static_cast<std::size_t>(data_codewords(version, opts.level));
  bit_writer bits{std::span<std::uint8_t>(data).first(data_count)};
  bits.put(0b0100, 4); // byte mode (Table 2)
  bits.put(static_cast<unsigned>(size), count_bits(version));
  for (std::size_t k = 0; k < size; ++k)
    bits.put(at(k), 8);
  const std::size_t room = data_count * 8 - bits.bits;
  bits.put(0, static_cast<int>(room < 4 ? room : 4)); // the terminator
  bits.put(0, static_cast<int>((8 - bits.bits % 8) % 8));
  for (unsigned pad = 0xEC; bits.bits < data_count * 8; pad ^= 0xECu ^ 0x11u)
    bits.put(pad, 8);
  std::array<std::uint8_t, static_cast<std::size_t>(raw_codewords(MaxVersion))> codewords{};
  const auto raw = static_cast<std::size_t>(raw_codewords(version));
  interleave(version, opts.level, std::span<const std::uint8_t>(data).first(data_count),
             std::span<std::uint8_t>(codewords).first(raw));
  symbol<MaxVersion> out(version, opts.level);
  symbol<MaxVersion> function(version, opts.level);
  const unsigned level = static_cast<unsigned>(level_index(opts.level));
  draw_functions(out, function, level);
  place(out, function, std::span<const std::uint8_t>(codewords).first(raw));
  const int mask = opts.mask == chosen_mask ? choose_mask(out, function, level) : opts.mask;
  apply_mask(out, function, mask);
  draw_format(out, function, level, mask);
  out.set_mask(mask);
  return out;
}

} // namespace detail

constexpr std::size_t byte_capacity(int version, ecc level) noexcept {
  const int bits = detail::data_codewords(version, level) * 8 - 4 - detail::count_bits(version);
  return static_cast<std::size_t>(bits / 8);
}

constexpr int version_for(std::size_t bytes, ecc level) noexcept {
  for (int version = min_version; version <= max_version; ++version)
    if (byte_capacity(version, level) >= bytes)
      return version;
  return 0;
}

template <int MaxVersion>
constexpr std::optional<symbol<MaxVersion>> encode(std::span<const std::uint8_t> text,
                                                   options opts) noexcept {
  return detail::encode_bytes<MaxVersion>([text](std::size_t k) -> unsigned { return text[k]; },
                                          text.size(), opts);
}

template <int MaxVersion>
constexpr std::optional<symbol<MaxVersion>> encode(std::string_view text, options opts) noexcept {
  return detail::encode_bytes<MaxVersion>(
      [text](std::size_t k) -> unsigned { return static_cast<unsigned char>(text[k]); },
      text.size(), opts);
}

} // namespace vtr::qr
