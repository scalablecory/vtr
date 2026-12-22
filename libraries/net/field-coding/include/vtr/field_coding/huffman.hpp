// The Huffman code of HPACK (RFC 7541 5.2 and Appendix B), which QPACK uses unchanged
// (RFC 9204 4.1.2), and the string literal over it: a length with an N-bit prefix whose
// next higher bit says Huffman, then the octets. Encoding is constexpr (prepared field
// sections); decoding is in src/huffman.cpp. No allocation.
//
// The table was generated from RFC 7541 Appendix B (decision 0048), not typed.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/field_coding/integer.hpp>

namespace vtr::field_coding {

// One symbol's code: its `bits` low bits of `code`, most significant first.
struct huffman_code {
  std::uint32_t code;
  std::uint8_t bits;
};

// RFC 7541 Appendix B, symbols 0 to 255 and EOS (256).
inline constexpr huffman_code huffman_table[257] = {
    {0x1ff8, 13},     {0x7fffd8, 23},   {0xfffffe2, 28},  {0xfffffe3, 28},  {0xfffffe4, 28},
    {0xfffffe5, 28},  {0xfffffe6, 28},  {0xfffffe7, 28},  {0xfffffe8, 28},  {0xffffea, 24},
    {0x3ffffffc, 30}, {0xfffffe9, 28},  {0xfffffea, 28},  {0x3ffffffd, 30}, {0xfffffeb, 28},
    {0xfffffec, 28},  {0xfffffed, 28},  {0xfffffee, 28},  {0xfffffef, 28},  {0xffffff0, 28},
    {0xffffff1, 28},  {0xffffff2, 28},  {0x3ffffffe, 30}, {0xffffff3, 28},  {0xffffff4, 28},
    {0xffffff5, 28},  {0xffffff6, 28},  {0xffffff7, 28},  {0xffffff8, 28},  {0xffffff9, 28},
    {0xffffffa, 28},  {0xffffffb, 28},  {0x14, 6},        {0x3f8, 10},      {0x3f9, 10},
    {0xffa, 12},      {0x1ff9, 13},     {0x15, 6},        {0xf8, 8},        {0x7fa, 11},
    {0x3fa, 10},      {0x3fb, 10},      {0xf9, 8},        {0x7fb, 11},      {0xfa, 8},
    {0x16, 6},        {0x17, 6},        {0x18, 6},        {0x0, 5},         {0x1, 5},
    {0x2, 5},         {0x19, 6},        {0x1a, 6},        {0x1b, 6},        {0x1c, 6},
    {0x1d, 6},        {0x1e, 6},        {0x1f, 6},        {0x5c, 7},        {0xfb, 8},
    {0x7ffc, 15},     {0x20, 6},        {0xffb, 12},      {0x3fc, 10},      {0x1ffa, 13},
    {0x21, 6},        {0x5d, 7},        {0x5e, 7},        {0x5f, 7},        {0x60, 7},
    {0x61, 7},        {0x62, 7},        {0x63, 7},        {0x64, 7},        {0x65, 7},
    {0x66, 7},        {0x67, 7},        {0x68, 7},        {0x69, 7},        {0x6a, 7},
    {0x6b, 7},        {0x6c, 7},        {0x6d, 7},        {0x6e, 7},        {0x6f, 7},
    {0x70, 7},        {0x71, 7},        {0x72, 7},        {0xfc, 8},        {0x73, 7},
    {0xfd, 8},        {0x1ffb, 13},     {0x7fff0, 19},    {0x1ffc, 13},     {0x3ffc, 14},
    {0x22, 6},        {0x7ffd, 15},     {0x3, 5},         {0x23, 6},        {0x4, 5},
    {0x24, 6},        {0x5, 5},         {0x25, 6},        {0x26, 6},        {0x27, 6},
    {0x6, 5},         {0x74, 7},        {0x75, 7},        {0x28, 6},        {0x29, 6},
    {0x2a, 6},        {0x7, 5},         {0x2b, 6},        {0x76, 7},        {0x2c, 6},
    {0x8, 5},         {0x9, 5},         {0x2d, 6},        {0x77, 7},        {0x78, 7},
    {0x79, 7},        {0x7a, 7},        {0x7b, 7},        {0x7ffe, 15},     {0x7fc, 11},
    {0x3ffd, 14},     {0x1ffd, 13},     {0xffffffc, 28},  {0xfffe6, 20},    {0x3fffd2, 22},
    {0xfffe7, 20},    {0xfffe8, 20},    {0x3fffd3, 22},   {0x3fffd4, 22},   {0x3fffd5, 22},
    {0x7fffd9, 23},   {0x3fffd6, 22},   {0x7fffda, 23},   {0x7fffdb, 23},   {0x7fffdc, 23},
    {0x7fffdd, 23},   {0x7fffde, 23},   {0xffffeb, 24},   {0x7fffdf, 23},   {0xffffec, 24},
    {0xffffed, 24},   {0x3fffd7, 22},   {0x7fffe0, 23},   {0xffffee, 24},   {0x7fffe1, 23},
    {0x7fffe2, 23},   {0x7fffe3, 23},   {0x7fffe4, 23},   {0x1fffdc, 21},   {0x3fffd8, 22},
    {0x7fffe5, 23},   {0x3fffd9, 22},   {0x7fffe6, 23},   {0x7fffe7, 23},   {0xffffef, 24},
    {0x3fffda, 22},   {0x1fffdd, 21},   {0xfffe9, 20},    {0x3fffdb, 22},   {0x3fffdc, 22},
    {0x7fffe8, 23},   {0x7fffe9, 23},   {0x1fffde, 21},   {0x7fffea, 23},   {0x3fffdd, 22},
    {0x3fffde, 22},   {0xfffff0, 24},   {0x1fffdf, 21},   {0x3fffdf, 22},   {0x7fffeb, 23},
    {0x7fffec, 23},   {0x1fffe0, 21},   {0x1fffe1, 21},   {0x3fffe0, 22},   {0x1fffe2, 21},
    {0x7fffed, 23},   {0x3fffe1, 22},   {0x7fffee, 23},   {0x7fffef, 23},   {0xfffea, 20},
    {0x3fffe2, 22},   {0x3fffe3, 22},   {0x3fffe4, 22},   {0x7ffff0, 23},   {0x3fffe5, 22},
    {0x3fffe6, 22},   {0x7ffff1, 23},   {0x3ffffe0, 26},  {0x3ffffe1, 26},  {0xfffeb, 20},
    {0x7fff1, 19},    {0x3fffe7, 22},   {0x7ffff2, 23},   {0x3fffe8, 22},   {0x1ffffec, 25},
    {0x3ffffe2, 26},  {0x3ffffe3, 26},  {0x3ffffe4, 26},  {0x7ffffde, 27},  {0x7ffffdf, 27},
    {0x3ffffe5, 26},  {0xfffff1, 24},   {0x1ffffed, 25},  {0x7fff2, 19},    {0x1fffe3, 21},
    {0x3ffffe6, 26},  {0x7ffffe0, 27},  {0x7ffffe1, 27},  {0x3ffffe7, 26},  {0x7ffffe2, 27},
    {0xfffff2, 24},   {0x1fffe4, 21},   {0x1fffe5, 21},   {0x3ffffe8, 26},  {0x3ffffe9, 26},
    {0xffffffd, 28},  {0x7ffffe3, 27},  {0x7ffffe4, 27},  {0x7ffffe5, 27},  {0xfffec, 20},
    {0xfffff3, 24},   {0xfffed, 20},    {0x1fffe6, 21},   {0x3fffe9, 22},   {0x1fffe7, 21},
    {0x1fffe8, 21},   {0x7ffff3, 23},   {0x3fffea, 22},   {0x3fffeb, 22},   {0x1ffffee, 25},
    {0x1ffffef, 25},  {0xfffff4, 24},   {0xfffff5, 24},   {0x3ffffea, 26},  {0x7ffff4, 23},
    {0x3ffffeb, 26},  {0x7ffffe6, 27},  {0x3ffffec, 26},  {0x3ffffed, 26},  {0x7ffffe7, 27},
    {0x7ffffe8, 27},  {0x7ffffe9, 27},  {0x7ffffea, 27},  {0x7ffffeb, 27},  {0xffffffe, 28},
    {0x7ffffec, 27},  {0x7ffffed, 27},  {0x7ffffee, 27},  {0x7ffffef, 27},  {0x7fffff0, 27},
    {0x3ffffee, 26},  {0x3fffffff, 30},
};

// ASCII lowercase of one character (field names go out lowercased in HTTP/2 and HTTP/3).
constexpr char lower(char ch) noexcept {
  return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + 32) : ch;
}

// Whether `text` lowercased equals `lowered`.
constexpr bool equal_lower(std::string_view lowered, std::string_view text) noexcept {
  if (lowered.size() != text.size())
    return false;
  for (std::size_t i = 0; i < text.size(); ++i)
    if (lowered[i] != lower(text[i]))
      return false;
  return true;
}

// Octets of the Huffman encoding of `text` (lowercased first when `lowercase`).
constexpr std::size_t huffman_size(std::string_view text, bool lowercase = false) noexcept {
  std::uint64_t bits = 0;
  for (char c : text)
    bits += huffman_table[static_cast<unsigned char>(lowercase ? lower(c) : c)].bits;
  return static_cast<std::size_t>((bits + 7) / 8);
}

// Writes the encoding (padded with EOS's leading ones) and returns its size; `out` must
// hold huffman_size(text, lowercase) octets.
constexpr std::size_t huffman_encode(std::string_view text, std::byte* out,
                                     bool lowercase = false) noexcept {
  std::uint64_t acc = 0;
  int n = 0;
  std::size_t o = 0;
  for (char c : text) {
    const huffman_code h = huffman_table[static_cast<unsigned char>(lowercase ? lower(c) : c)];
    acc = (acc << h.bits) | h.code;
    n += h.bits;
    while (n >= 8) {
      n -= 8;
      out[o++] = static_cast<std::byte>(acc >> n);
    }
  }
  if (n > 0)
    out[o++] = static_cast<std::byte>((acc << (8 - n)) | (0xffu >> n));
  return o;
}

// Decodes `in`, writing at most out.size() octets; returns the decoded length (which may
// exceed out.size(): then only a prefix was written). The whole input is validated:
// `huffman` for EOS inside, padding longer than 7 bits, or padding that is not all ones.
std::expected<std::size_t, error> huffman_decode(std::span<const std::byte> in,
                                                 std::span<char> out) noexcept;

// --- string literals (RFC 7541 5.2, RFC 9204 4.1.2) ---------------------------------------
//
// `Prefix` is the length's prefix (7 in HPACK; 7, 5 or 3 in QPACK), fixed by each
// representation, so a template parameter; the bit above it is H. The bits above H are
// left zero: a representation ORs its own into the first octet after encode_string.

// Octets of the literal: Huffman when it is no longer than the raw string (and `huffman`
// allows it), as in RFC 7541's Appendix C.
template <int Prefix = 7>
constexpr std::size_t string_size(std::string_view text, bool lowercase = false,
                                  bool huffman = true) noexcept {
  const std::size_t h = huffman_size(text, lowercase);
  const std::size_t len = huffman && h <= text.size() ? h : text.size();
  return integer_size(static_cast<std::uint32_t>(len), Prefix) + len;
}

// Writes the literal; `out` must hold string_size<Prefix>(text, lowercase, huffman) octets.
template <int Prefix = 7>
constexpr std::size_t encode_string(std::byte* out, std::string_view text, bool lowercase = false,
                                    bool huffman = true) noexcept {
  static_assert(Prefix >= 1 && Prefix <= 7);
  const std::size_t h = huffman_size(text, lowercase);
  if (huffman && h <= text.size()) {
    const std::size_t n = encode_integer(out, static_cast<std::uint32_t>(h), Prefix,
                                         static_cast<std::uint8_t>(1u << Prefix));
    return n + huffman_encode(text, out + n, lowercase);
  }
  std::size_t n = encode_integer(out, static_cast<std::uint32_t>(text.size()), Prefix, 0);
  for (char c : text)
    out[n++] = static_cast<std::byte>(lowercase ? lower(c) : c);
  return n;
}

// A literal as received: its octets (a view into the input) and whether they are
// Huffman-coded.
struct string_ref {
  std::span<const std::byte> raw; // the octets as sent
  bool huffman;
};

// Reads the literal whose header starts at `in[out_at]`, finds its octets and moves
// `out_at` past them (a position read and advanced, as a decoder walks a section).
// `truncated` when they run past `in`; `out_at` is then unspecified.
template <int Prefix = 7>
constexpr std::expected<string_ref, error> read_string(std::span<const std::byte> in,
                                                       std::size_t& out_at) noexcept {
  static_assert(Prefix >= 1 && Prefix <= 7);
  if (out_at >= in.size())
    return std::unexpected(error::truncated);
  const bool h = (static_cast<std::uint8_t>(in[out_at]) & (1u << Prefix)) != 0;
  auto len = decode_integer(in.subspan(out_at), Prefix);
  if (!len)
    return std::unexpected(len.error());
  out_at += len->used;
  if (len->value > in.size() - out_at)
    return std::unexpected(error::truncated);
  string_ref r{in.subspan(out_at, len->value), h};
  out_at += len->value;
  return r;
}

// Decodes a literal into `out` (at most out.size() octets written); returns its length,
// which may exceed out.size(), as huffman_decode's.
inline std::expected<std::size_t, error> decode_string(const string_ref& literal,
                                                       std::span<char> out) noexcept {
  if (literal.huffman)
    return huffman_decode(literal.raw, out);
  const std::size_t n = literal.raw.size() < out.size() ? literal.raw.size() : out.size();
  if (n)
    std::memcpy(out.data(), literal.raw.data(), n);
  return literal.raw.size();
}

} // namespace vtr::field_coding
