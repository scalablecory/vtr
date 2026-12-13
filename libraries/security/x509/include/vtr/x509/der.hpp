// A strict DER reader (ITU-T X.690 section 10, the distinguished rules) over a caller's
// bytes. Zero-copy: elements are views into the input, which must outlive them.
//
// Accepted: low tag numbers (0 to 30) of any class; definite lengths in the shortest form,
// at most four length octets; for the typed reads, the primitive or constructed form the
// type requires. Refused: the high-tag-number form, the indefinite form, non-minimal
// lengths, an element running past its container, and (by `finish`) trailing bytes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/x509/error.hpp>

namespace vtr::x509::der {

using bytes = std::span<const std::byte>;

namespace tag {
inline constexpr std::uint8_t boolean = 0x01;
inline constexpr std::uint8_t integer = 0x02;
inline constexpr std::uint8_t bit_string = 0x03;
inline constexpr std::uint8_t octet_string = 0x04;
inline constexpr std::uint8_t null = 0x05;
inline constexpr std::uint8_t oid = 0x06;
inline constexpr std::uint8_t utf8_string = 0x0c;
inline constexpr std::uint8_t printable_string = 0x13;
inline constexpr std::uint8_t ia5_string = 0x16;
inline constexpr std::uint8_t utc_time = 0x17;
inline constexpr std::uint8_t generalized_time = 0x18;
inline constexpr std::uint8_t sequence = 0x30;
inline constexpr std::uint8_t set = 0x31;
inline constexpr std::uint8_t constructed = 0x20;
// [n] context-specific, primitive (IMPLICIT over a primitive type) or constructed.
constexpr std::uint8_t context(std::uint8_t n) { return static_cast<std::uint8_t>(0x80 | n); }
constexpr std::uint8_t context_constructed(std::uint8_t n) {
  return static_cast<std::uint8_t>(0xa0 | n);
}
} // namespace tag

struct element {
  std::uint8_t tag = 0;
  bytes content;  // the value octets
  bytes encoding; // tag, length and value
};

struct bit_string {
  bytes data;               // the octets after the unused-bits count
  std::uint8_t unused_bits; // 0 to 7; those bits of the last octet are zero
};

// Seconds since 1970-01-01T00:00:00Z (proleptic Gregorian, no leap seconds).
using seconds = std::int64_t;

// Days from 1970-01-01 to y-m-d (Gregorian; m 1-12, d 1-31).
constexpr std::int64_t days_from_civil(std::int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
  const auto yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

class reader {
public:
  constexpr reader() = default;
  constexpr explicit reader(bytes in) : in_(in) {}

  bool empty() const { return in_.empty(); }
  bytes remaining() const { return in_; }
  // The next element's tag, or -1 at the end.
  int peek() const { return in_.empty() ? -1 : static_cast<int>(in_[0]); }

  // The next element, whatever its tag.
  result<element> next();
  // The next element, which must have `t` (else unexpected_tag; truncated at the end).
  result<element> read(std::uint8_t t);
  // A constructed element with tag `t`, as a reader over its content.
  result<reader> enter(std::uint8_t t);
  // trailing_data unless every byte has been read.
  result<void> finish() const;

  // Typed reads (each checks the tag and the DER rules of the type).
  result<bytes> integer();   // the content octets, minimal two's complement
  result<bool> boolean();    // 0x00 or 0xff
  result<void> null();       // empty content
  result<bytes> oid();       // the content octets, each subidentifier minimal
  result<bit_string> bits(); // BIT STRING
  result<bytes> octets();    // OCTET STRING
  result<seconds> time();    // UTCTime or GeneralizedTime (RFC 5280 4.1.2.5)

private:
  bytes in_;
};

// Checks INTEGER content octets: non-empty and minimal (X.690 8.3.2).
result<void> check_integer(bytes content);
// Decodes BIT STRING content octets (X.690 8.6, 11.2): an unused-bits count of at most 7,
// zero for an empty string, and those bits zero. For IMPLICIT-tagged bit strings.
result<bit_string> decode_bit_string(bytes content);
// A non-negative INTEGER's value, which must fit 64 bits.
result<std::uint64_t> to_u64(bytes integer_content);
// Checks OBJECT IDENTIFIER content octets (X.690 8.19): non-empty, every subidentifier
// in the fewest octets, the last octet terminating one.
result<void> check_oid(bytes content);
// Decodes UTCTime (YYMMDDHHMMSSZ; YY < 50 is 20YY, else 19YY) or GeneralizedTime
// (YYYYMMDDHHMMSSZ, no fraction) content, by the element's tag.
result<seconds> decode_time(std::uint8_t t, bytes content);

inline bool equal(bytes a, bytes b) {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i] != b[i])
      return false;
  return true;
}

// The content octets of an OID written in its dotted-free encoded form, for constants:
// `oid_bytes<0x55, 0x1d, 0x13>` is 2.5.29.19.
template <std::uint8_t... B>
inline constexpr std::byte oid_bytes_v[] = {std::byte{B}...};

inline std::string_view as_chars(bytes b) {
  return {reinterpret_cast<const char*>(b.data()), b.size()};
}

} // namespace vtr::x509::der
