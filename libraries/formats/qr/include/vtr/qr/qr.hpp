// QR codes (ISO/IEC 18004:2015, Model 2): a text in one byte-mode segment, at error
// correction level L, M, Q or H, in the smallest version from 1 to 40 that holds it, its mask
// the one of the eight that the standard's penalty rules (7.8.3) score lowest, or one the
// caller names.
//
//   // At run time, into a symbol of at most version 3 (29 x 29 modules):
//   std::optional<qr::symbol<3>> code = qr::encode<3>("http://192.168.0.103");
//   if (code) for (int y = 0; y < code->size(); ++y) ... code->dark(x, y) ...
//
//   // In a constant expression: the program holds only the modules.
//   constexpr const auto& fixed = qr::fixed<"http://vtr.local">;
//
// Everything is `constexpr` and allocates nothing: a `symbol<MaxVersion>` holds the modules
// of a symbol of up to that version (a bit each, (17 + 4 * MaxVersion)^2 bits), and encode
// works in arrays of its own on the stack sized by MaxVersion (data and error correction
// codewords and a map of the function patterns: its frame on x86-64 is about 0.5 KiB at
// version 3, 1.6 KiB at 10 and 14.4 KiB at 40, the README's "Limits and frames").
// The symbol has no quiet zone: whoever draws it leaves four light modules around it
// (5.3.8).
//
// The parts, in the standard's order: the bit stream (7.4: mode indicator 0100, the
// character count in 8 bits for versions 1 to 9 and 16 for 10 to 40, the bytes, a
// terminator of up to four zero bits, zero bits to a byte, then the pad codewords 0xEC and
// 0x11 in turn), the error correction codewords per block and the blocks interleaved (7.5,
// 7.6; detail/reed_solomon.hpp), the function patterns (6.3), the codewords placed in
// two-module columns from the bottom right (7.7.3), the mask (7.8) and the format and
// version information (7.9, 7.10). Other modes (numeric, alphanumeric, kanji), ECI, mixed
// segments, Structured Append and Micro QR are not implemented: a text in any of them is
// still a valid byte-mode symbol, only larger.
//
// Sources: ISO/IEC 18004:2015 (the tables are in detail/tables.hpp with their clauses).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace vtr::qr {

// The error correction level (Table 12: the share of codewords that can be restored).
enum class ecc : std::uint8_t {
  low,      // L, about 7 %
  medium,   // M, about 15 %
  quartile, // Q, about 25 %
  high,     // H, about 30 %
};

inline constexpr int min_version = 1;
inline constexpr int max_version = 40;
// encode's options::mask for the mask the penalty rules choose.
inline constexpr int chosen_mask = -1;

// The modules along a side of a symbol of `version` (5.3.1: 21 to 177).
constexpr int size_of(int version) noexcept { return 17 + 4 * version; }

// The most bytes one byte-mode segment holds at `version` and `level` (Table 7's byte
// column): the data codewords less the mode indicator's and count's bits.
constexpr std::size_t byte_capacity(int version, ecc level) noexcept;

// The smallest version whose byte capacity at `level` holds `bytes`, 0 when none does.
constexpr int version_for(std::size_t bytes, ecc level) noexcept;

// How a text is encoded.
struct options {
  ecc level = ecc::medium;
  int min_version = qr::min_version; // the smallest version taken (a fixed size), 1 to 40
  int mask = chosen_mask;            // 0 to 7, or chosen_mask: the penalty rules' choice

  [[nodiscard]] constexpr bool valid() const noexcept {
    return min_version >= qr::min_version && min_version <= qr::max_version &&
           mask >= chosen_mask && mask <= 7;
  }
};

// A symbol's modules seen apart from its version bound, for whoever draws symbols of several
// bounds: a view of the symbol (symbol::view), valid while it lives and as it changes; a
// default one is no symbol (size 0).
class modules {
public:
  constexpr modules() noexcept = default;
  // For symbol::view only.
  constexpr modules(const std::uint8_t* bits, int size) noexcept : bits_(bits), size_(size) {}

  // Modules along a side; 0 for no symbol.
  [[nodiscard]] constexpr int size() const noexcept { return size_; }
  // Whether the module at `column`, `row` (0 to size() - 1, from the top left) is dark.
  [[nodiscard]] constexpr bool dark(int column, int row) const noexcept {
    const std::size_t at = static_cast<std::size_t>(row) * static_cast<std::size_t>(size_) +
                           static_cast<std::size_t>(column);
    return ((bits_[at / 8] >> (at % 8)) & 1u) != 0;
  }

private:
  const std::uint8_t* bits_ = nullptr; // the symbol's, row-major from the top left, bit 0 first
  int size_ = 0;
};

// A symbol of at most version MaxVersion: its version, level, mask and modules.
template <int MaxVersion = max_version>
class symbol {
  static_assert(MaxVersion >= min_version && MaxVersion <= max_version,
                "a QR symbol's version is 1 to 40");

public:
  static constexpr int max_size = size_of(MaxVersion);
  static constexpr std::size_t bit_bytes =
      (static_cast<std::size_t>(max_size) * static_cast<std::size_t>(max_size) + 7) / 8;

  [[nodiscard]] constexpr int version() const noexcept { return version_; }
  // Modules along a side.
  [[nodiscard]] constexpr int size() const noexcept { return size_of(version_); }
  [[nodiscard]] constexpr ecc level() const noexcept { return level_; }
  [[nodiscard]] constexpr int mask() const noexcept { return mask_; }
  // Whether the module at `column`, `row` (0 to size() - 1, from the top left) is dark.
  [[nodiscard]] constexpr bool dark(int column, int row) const noexcept {
    const std::size_t at = index(column, row);
    return ((bits_[at / 8] >> (at % 8)) & 1u) != 0;
  }
  // Its modules, as a view that knows no bound (modules): valid while this symbol lives.
  [[nodiscard]] constexpr qr::modules view() const noexcept { return {bits_.data(), size()}; }

  // For encode only: a symbol of `version` with every module light.
  constexpr symbol(int version, ecc level) noexcept
      : version_(static_cast<std::uint8_t>(version)), level_(level) {}
  constexpr void set(int column, int row, bool on) noexcept {
    const std::size_t at = index(column, row);
    const auto bit = static_cast<std::uint8_t>(1u << (at % 8));
    bits_[at / 8] = static_cast<std::uint8_t>(on ? bits_[at / 8] | bit : bits_[at / 8] & ~bit);
  }
  constexpr void flip(int column, int row) noexcept {
    const std::size_t at = index(column, row);
    bits_[at / 8] = static_cast<std::uint8_t>(bits_[at / 8] ^ (1u << (at % 8)));
  }
  constexpr void set_mask(int mask) noexcept { mask_ = static_cast<std::uint8_t>(mask); }
  // For encode's penalty rules only: the module at index `at`, counted row by row from the
  // top left, 1 dark.
  [[nodiscard]] constexpr unsigned cell(std::size_t at) const noexcept {
    return (bits_[at / 8] >> (at % 8)) & 1u;
  }

private:
  [[nodiscard]] constexpr std::size_t index(int x, int y) const noexcept {
    return static_cast<std::size_t>(y) * static_cast<std::size_t>(size()) +
           static_cast<std::size_t>(x);
  }

  std::uint8_t version_; // 1 to MaxVersion
  ecc level_;
  std::uint8_t mask_ = 0;                      // 0 to 7, set by encode
  std::array<std::uint8_t, bit_bytes> bits_{}; // row-major from the top left, bit 0 first
};

// `text` as a symbol of at most version MaxVersion by `opts` (the header comment), or
// std::nullopt when it holds more bytes than byte_capacity(MaxVersion, opts.level). Panics
// when `opts` is not valid() or its min_version is past MaxVersion.
template <int MaxVersion = max_version>
constexpr std::optional<symbol<MaxVersion>> encode(std::span<const std::uint8_t> text,
                                                   options opts = {}) noexcept;
template <int MaxVersion = max_version>
constexpr std::optional<symbol<MaxVersion>> encode(std::string_view text,
                                                   options opts = {}) noexcept;

// A text known at compile time, as `fixed`'s template argument.
template <std::size_t N>
struct fixed_text {
  // NOLINTNEXTLINE(google-explicit-constructor): a literal is the argument
  consteval fixed_text(const char (&s)[N]) noexcept {
    for (std::size_t k = 0; k < N; ++k)
      chars[k] = s[k];
  }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {chars, N - 1}; }
  char chars[N]{};
};

// The symbol of `Text` at `Level`, built at compile time in the smallest version that holds
// it, the mask the penalty rules choose: a program holds its modules and nothing else.
// Clang's default limit on a constant expression's steps (-fconstexpr-steps) holds a
// symbol up to version 4 (62 bytes at M, 78 at L); a larger one needs that limit raised,
// or encode at run time.
template <fixed_text Text, ecc Level = ecc::medium>
inline constexpr symbol<version_for(Text.view().size(), Level)> fixed =
    *encode<version_for(Text.view().size(), Level)>(Text.view(), {.level = Level});

} // namespace vtr::qr

#include <vtr/qr/detail/encode_impl.hpp>
