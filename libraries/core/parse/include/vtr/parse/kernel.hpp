// The vocabulary a parsing kernel is written in: a parser written once over an iterator, run
// fast over pointers into one buffer and, for the few bytes of a decision that straddles two
// buffers, over the seam iterator (seam.hpp).
//
// A kernel is a class holding its position in the grammar, with
//
//   template <class It, class End, class Sink>
//   parse::status run(It& pos, End end, Sink& sink);
//
// It hands each token to the sink as it decides it, in pieces when a token continues past
// `end`, and returns need_more with `pos` at the first byte it could not decide: what is
// left before `end` is shorter than the grammar's lookahead. The bytes that a scan passed
// are decided: the kernel hands them over before it waits, and `pos` is past them. It checks
// yield_now(pos) at each point where it could resume, before every decision, and returns
// yielded when that is true: constant false for a pointer (the check compiles away), true
// for a seam iterator once it has moved, so the slow iterator runs for one decision only.
//
// The helpers below are what a kernel's source uses instead of branching on its iterator:
// available(), peek() and distance() for any iterator, and find<Class>(), the first byte
// of a byte class, which scans 16-byte SSE2 or NEON blocks over pointers (never reading
// past `end`: the last part block is a plain loop) and is a plain loop for any other
// iterator. VTR_PARSE_NO_SIMD selects the plain loop everywhere.
//
// Sources: the gap review's parsing design (07-parsing.md under plan/reviews), "The kernel"
// and "Seams".
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

#if defined(__SSE2__) && !defined(VTR_PARSE_NO_SIMD)
#include <emmintrin.h>
#define VTR_PARSE_SSE2 1
#elif defined(__aarch64__) && defined(__ARM_NEON) && !defined(VTR_PARSE_NO_SIMD)
#include <arm_neon.h>
#define VTR_PARSE_NEON 1
#endif

namespace vtr::parse {

// What a kernel's run() ended with.
enum class status : std::uint8_t {
  need_more, // every byte before `pos` decided; the rest (shorter than the lookahead) waits
  yielded,   // the iterator asked to leave (yield_now); call again with a faster one
  done,      // the message ended at `pos`
  failed,    // the message is refused; the kernel says why
};

// --- pointers: the fast instantiation ----------------------------------------------------

// Never: a pointer is the fast iterator.
constexpr bool yield_now(const char*) noexcept { return false; }
// Whether at least `count` bytes lie in [pos, end).
constexpr bool available(const char* pos, const char* end, std::size_t count) noexcept {
  return static_cast<std::size_t>(end - pos) >= count;
}
// The byte `ahead` places after `pos`; available(pos, end, ahead + 1) must hold.
constexpr char peek(const char* pos, std::size_t ahead) noexcept { return pos[ahead]; }
// The bytes from `from` to `to`.
constexpr std::size_t distance(const char* from, const char* to) noexcept {
  return static_cast<std::size_t>(to - from);
}
// [first, last) as a span: for a pointer, always one buffer.
constexpr std::span<const char> span_of(const char* first, const char* last) noexcept {
  return {first, last};
}

// --- byte classes -------------------------------------------------------------------------

// A byte class is a type with `static constexpr bool test(unsigned char)` (true for a byte
// that stops the scan) and, when it has a vector form, `static constexpr bool vector = true`
// and `static block match(block)` (all ones in each stopping lane).

#if VTR_PARSE_SSE2
using block = __m128i;
inline block load_block(const char* at) noexcept {
  return _mm_loadu_si128(reinterpret_cast<const __m128i*>(at));
}
// One bit per lane, lane 0 lowest.
inline std::uint32_t lanes(block matches) noexcept {
  return static_cast<std::uint32_t>(_mm_movemask_epi8(matches));
}
inline std::size_t first_lane(std::uint32_t bits) noexcept {
  return static_cast<std::size_t>(__builtin_ctz(bits));
}
#elif VTR_PARSE_NEON
using block = uint8x16_t;
inline block load_block(const char* at) noexcept {
  return vld1q_u8(reinterpret_cast<const std::uint8_t*>(at));
}
// NEON has no movemask: narrowing each 16-bit lane by 4 bits leaves 4 bits per byte.
inline std::uint64_t lanes(block matches) noexcept {
  return vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(matches), 4)), 0);
}
inline std::size_t first_lane(std::uint64_t bits) noexcept {
  return static_cast<std::size_t>(__builtin_ctzll(bits)) / 4;
}
#endif

// A byte that cannot be in an HTTP field value (RFC 9110 5.5: SP, HTAB, VCHAR and obs-text
// can): a control other than HTAB, or DEL. CR is one, so the scan of a value stops at its
// line's end.
struct not_field_value {
  static constexpr bool test(unsigned char byte) noexcept {
    return (byte < 0x20 && byte != '\t') || byte == 0x7f;
  }
#if VTR_PARSE_SSE2
  static constexpr bool vector = true;
  static block match(block bytes) noexcept {
    const block ctl = _mm_cmpeq_epi8(_mm_min_epu8(bytes, _mm_set1_epi8(0x1f)), bytes); // <= 0x1f
    return _mm_or_si128(_mm_andnot_si128(_mm_cmpeq_epi8(bytes, _mm_set1_epi8('\t')), ctl),
                        _mm_cmpeq_epi8(bytes, _mm_set1_epi8(0x7f)));
  }
#elif VTR_PARSE_NEON
  static constexpr bool vector = true;
  static block match(block bytes) noexcept {
    const block ctl =
        vbicq_u8(vcltq_u8(bytes, vdupq_n_u8(0x20)), vceqq_u8(bytes, vdupq_n_u8('\t')));
    return vorrq_u8(ctl, vceqq_u8(bytes, vdupq_n_u8(0x7f)));
  }
#else
  static constexpr bool vector = false;
#endif
};

// A byte that cannot be in an HTTP request target (VCHAR only): SP and below, DEL and above.
struct not_visible {
  static constexpr bool test(unsigned char byte) noexcept { return byte <= 0x20 || byte >= 0x7f; }
#if VTR_PARSE_SSE2
  static constexpr bool vector = true;
  static block match(block bytes) noexcept {
    return _mm_or_si128(_mm_cmpeq_epi8(_mm_min_epu8(bytes, _mm_set1_epi8(0x20)), bytes),
                        _mm_cmpeq_epi8(_mm_max_epu8(bytes, _mm_set1_epi8(0x7f)), bytes));
  }
#elif VTR_PARSE_NEON
  static constexpr bool vector = true;
  static block match(block bytes) noexcept {
    return vorrq_u8(vcleq_u8(bytes, vdupq_n_u8(0x20)), vcgeq_u8(bytes, vdupq_n_u8(0x7f)));
  }
#else
  static constexpr bool vector = false;
#endif
};

// A byte outside a 256-entry table (`Table[byte]` true for the bytes that continue the
// scan): the RFC 9110 token, for instance. No vector form: a table lookup per byte.
template <const bool (&Table)[256]>
struct outside {
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) noexcept { return !Table[byte]; }
};

// --- scans ----------------------------------------------------------------------------------

// The first byte of [pos, end) in Class, or `end`. Over pointers with a vector form, whole
// 16-byte blocks first, then the bytes after the last whole block one at a time; over any
// other iterator, one byte at a time.
template <class Class, class It, class End>
It find(It pos, End end) noexcept {
#if VTR_PARSE_SSE2 || VTR_PARSE_NEON
  if constexpr (Class::vector && std::is_same_v<It, const char*>) {
    for (; end - pos >= 16; pos += 16)
      if (const auto bits = lanes(Class::match(load_block(pos))))
        return pos + first_lane(bits);
  }
#endif
  while (!(pos == end) && !Class::test(static_cast<unsigned char>(*pos)))
    ++pos;
  return pos;
}

} // namespace vtr::parse
