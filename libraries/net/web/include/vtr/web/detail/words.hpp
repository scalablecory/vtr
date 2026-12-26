// What the matcher (match.hpp) does to a request's path a word at a time: comparing it with a
// constant, finding a segment's end and a '%', and decoding its escaped unreserved
// characters (RFC 3986 2.3, 6.2.2.2). No function reads outside the bytes it is given; one
// that reads before them says so. The byte order is little-endian, as every target's is.
//
// A hosted program searches long texts with memchr; an image, whose memchr is a loop over
// bytes, searches them here by words.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

// A function that only a path with an escape runs: compiled for size, never inlined. Not
// `cold` with GCC, which then doubles the mispredicted branches of a path with an escape.
#if defined(__clang__)
#define VTR_WEB_RARE [[clang::minsize, gnu::noinline]]
#else
#define VTR_WEB_RARE [[gnu::noinline]]
#endif

namespace vtr::web::detail {

static_assert(std::endian::native == std::endian::little,
              "web: the matcher reads a path's words as little-endian numbers");

// The builtin, since a freestanding build calls std::memcpy for each word.
template <class Word>
[[gnu::always_inline]] inline Word load_word(const char* p) noexcept {
  Word word;
  __builtin_memcpy(&word, p, sizeof word);
  return word;
}

// 0x80 in each byte of `word` that is `c`. A byte above the first of them may be marked too,
// when it is `c` with its lowest bit flipped.
constexpr std::uint64_t bytes_equal(std::uint64_t word, char c) noexcept {
  constexpr std::uint64_t ones = 0x0101010101010101u, highs = 0x8080808080808080u;
  const std::uint64_t x = word ^ (ones * static_cast<unsigned char>(c));
  return (x - ones) & ~x & highs;
}

// The bytes p[0, min(n, 8)), zero above them.
[[gnu::always_inline]] inline std::uint64_t load_up_to_8(const char* p, std::size_t n) noexcept {
  if (n >= 8)
    return load_word<std::uint64_t>(p);
  if (n >= 4)
    return load_word<std::uint32_t>(p) | std::uint64_t{load_word<std::uint32_t>(p + n - 4)}
                                             << (8 * (n - 4));
  if (n == 0)
    return 0;
  const auto byte = [p](std::size_t i) {
    return std::uint64_t{static_cast<unsigned char>(p[i])} << (8 * i);
  };
  return byte(0) | byte(n >> 1) | byte(n - 1);
}

// The word of the constant characters from[0, sizeof(Word)).
template <class Word>
consteval Word word_of(const char* from) noexcept {
  std::array<char, sizeof(Word)> bytes{};
  for (std::size_t i = 0; i < sizeof(Word); ++i)
    bytes[i] = from[i];
  return std::bit_cast<Word>(bytes);
}

// Whether p[0, Size) is Text[At, At + Size), `Text` an array of constant characters.
template <const auto& Text, std::size_t At, std::size_t Size>
[[gnu::always_inline]] inline bool equals_text(const char* p) noexcept {
  using std::uint16_t, std::uint32_t, std::uint64_t;
  if constexpr (Size == 0) {
    return true;
  } else if constexpr (Size > 16) {
    return equals_text<Text, At, 16>(p) && equals_text<Text, At + 16, Size - 16>(p + 16);
  } else if constexpr (Size > 8) { // two words that overlap
    constexpr auto first = word_of<uint64_t>(&Text[At]);
    constexpr auto last = word_of<uint64_t>(&Text[At + Size - 8]);
    return ((load_word<uint64_t>(p) ^ first) | (load_word<uint64_t>(p + Size - 8) ^ last)) == 0;
  } else if constexpr (Size == 8) {
    constexpr auto all = word_of<uint64_t>(&Text[At]);
    return load_word<uint64_t>(p) == all;
  } else if constexpr (Size > 4) {
    constexpr auto first = word_of<uint32_t>(&Text[At]);
    constexpr auto last = word_of<uint32_t>(&Text[At + Size - 4]);
    return ((load_word<uint32_t>(p) ^ first) | (load_word<uint32_t>(p + Size - 4) ^ last)) == 0;
  } else if constexpr (Size == 4) {
    constexpr auto all = word_of<uint32_t>(&Text[At]);
    return load_word<uint32_t>(p) == all;
  } else if constexpr (Size == 3) {
    constexpr auto first = word_of<uint16_t>(&Text[At]);
    constexpr char last = Text[At + 2];
    return load_word<uint16_t>(p) == first && p[2] == last;
  } else if constexpr (Size == 2) {
    constexpr auto all = word_of<uint16_t>(&Text[At]);
    return load_word<uint16_t>(p) == all;
  } else {
    constexpr char all = Text[At];
    return *p == all;
  }
}

// Whether p[0, n) holds a '%'.
inline bool holds_percent(const char* p, std::size_t n) noexcept {
#if __STDC_HOSTED__
  if (n > 32)
    return std::memchr(p, '%', n) != nullptr;
  for (; n > 8; p += 8, n -= 8)
    if (bytes_equal(load_word<std::uint64_t>(p), '%') != 0)
      return true;
  return bytes_equal(load_up_to_8(p, n), '%') != 0;
#else // the fewest bytes of code
  for (; n != 0; --n, ++p)
    if (*p == '%')
      return true;
  return false;
#endif
}

// segment_end (below) of a segment that p[0, 8) does not end, n over 8.
[[gnu::noinline]] inline std::size_t long_segment_end(const char* p, std::size_t n,
                                                      bool& out_percent) noexcept {
#if __STDC_HOSTED__
  const void* const slash = std::memchr(p + 8, '/', n - 8);
  const std::size_t end =
      slash != nullptr ? static_cast<std::size_t>(static_cast<const char*>(slash) - p) : n;
  out_percent = out_percent || std::memchr(p + 8, '%', end - 8) != nullptr;
  return end;
#else
  for (std::size_t at = 8;; at += 8) {
    const std::uint64_t word = load_up_to_8(p + at, n - at);
    const std::uint64_t slash = bytes_equal(word, '/'), percent = bytes_equal(word, '%');
    if (slash != 0) {
      out_percent = out_percent || (percent & (slash - 1)) != 0;
      return at + static_cast<std::size_t>(std::countr_zero(slash)) / 8;
    }
    out_percent = out_percent || percent != 0;
    if (n - at <= 8)
      return n;
  }
#endif
}

// The length of the segment at p, up to a '/' or n (over 0), and whether it holds a '%'. With
// `Before`, p[-7, 0) are bytes of the path too, and a rest of under 8 bytes is one load and a
// shift.
template <bool Before>
[[gnu::always_inline]] inline std::size_t segment_end(const char* p, std::size_t n,
                                                      bool& out_percent) noexcept {
  const std::uint64_t word = n >= 8   ? load_word<std::uint64_t>(p)
                             : Before ? load_word<std::uint64_t>(p + n - 8) >> (64 - 8 * n)
                                      : load_up_to_8(p, n);
  const std::uint64_t slash = bytes_equal(word, '/'), percent = bytes_equal(word, '%');
  if (slash != 0) {
    out_percent = (percent & (slash - 1)) != 0; // before the first '/'
    return static_cast<std::size_t>(std::countr_zero(slash)) / 8;
  }
  out_percent = percent != 0;
  return n <= 8 ? n : long_segment_end(p, n, out_percent);
}

// The same as one function, for a table that would hold many copies (match.hpp).
template <bool Before>
[[gnu::noinline]] inline std::size_t shared_segment_end(const char* p, std::size_t n,
                                                        bool& out_percent) noexcept {
  return segment_end<Before>(p, n, out_percent);
}

// The unreserved character that the '%' at p[0] escapes in p[0, n), or 0 for any other octet
// or no escape.
VTR_WEB_RARE inline char unreserved_escape(const char* p, std::size_t n) noexcept {
  if (n < 3)
    return 0;
  std::uint32_t octet = 0;
  for (int i = 1; i <= 2; ++i) {
    std::uint32_t digit = static_cast<unsigned char>(p[i]) - std::uint32_t{'0'};
    if (digit > 9) {
      digit = (static_cast<unsigned char>(p[i]) | 32u) - std::uint32_t{'a'};
      if (digit > 5)
        return 0;
      digit += 10;
    }
    octet = octet * 16 + digit;
  }
  const bool unreserved = (octet | 32) - 'a' < 26 || octet - '0' < 10 || octet == '-' ||
                          octet == '.' || octet == '_' || octet == '~';
  return unreserved ? static_cast<char>(octet) : '\0';
}

// Writes the path p[0, end - p), which starts with a '/', to `out` with its escaped
// unreserved characters decoded, and returns the end of what it wrote. Each segment is cut
// after longest + 1 characters, and nothing is written after segments + 1 segments: `out`
// holds (segments + 1) * (longest + 2) characters.
[[gnu::always_inline]] inline char* decode_unreserved(const char* p, const char* end, char* out,
                                                      std::size_t longest,
                                                      std::size_t segments) noexcept {
  const char* cut = nullptr; // where the segment being written ends at the latest
  std::size_t slashes = 0;
  for (; p != end; ++p) {
    char c = *p;
    if (c == '/') {
      if (slashes++ > segments)
        break;
      cut = out + longest + 2;
    } else if (c == '%') {
      if (const char plain = unreserved_escape(p, static_cast<std::size_t>(end - p))) {
        c = plain;
        p += 2;
      }
    }
    if (out != cut)
      *out++ = c;
  }
  return out;
}

} // namespace vtr::web::detail
