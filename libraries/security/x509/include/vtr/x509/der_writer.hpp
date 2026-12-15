// A DER writer (ITU-T X.690 section 10) into a caller's buffer: the inverse of der.hpp's
// reader, for the elements a certificate needs (decision 0108 item 19).
//
// Every element is written in the distinguished form: definite lengths in the fewest
// octets (at most four), minimal INTEGERs, BOOLEAN 0x00 or 0xff, low tag numbers only. A
// constructed element is opened with `open`, its content written after it, and its length
// backpatched by `close`; a content of 128 octets or more moves right by the extra length
// octets then, so a writer needs no second buffer.
//
// Errors (decision 0096): the caller sized the buffer, so a write past its end throws
// `vtr::out_of_space` (`errc::no_space`), as does a content over 2^32 - 1 octets; a time
// outside what RFC 5280 4.1.2.5 can encode throws `vtr::invalid_argument`
// (`errc::invalid_argument`). After a throw the writer holds what it had written before
// the failed call; it is meant to be dropped.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/x509/der.hpp>

namespace vtr::x509::der {

// Writes DER elements one after another into `out` (see the header comment).
class writer {
public:
  // `out` must outlive the writer and what written() returns.
  explicit writer(std::span<std::byte> out) noexcept : out_(out) {}

  // An open constructed element: where its length octet waits for close().
  struct mark {
    std::size_t at;
  };

  // Writes `tag` and a placeholder length; the content follows. Throws: `out_of_space`.
  mark open(std::uint8_t tag);
  // Sets the length of the element `opened` to what was written since, in the fewest
  // octets. Elements close innermost first. Throws: `out_of_space` when the long form
  // does not fit, or the content is over 2^32 - 1 octets.
  void close(mark opened);

  // One element of `tag` with `content` as its value. Throws: `out_of_space`.
  void element(std::uint8_t tag, bytes content);
  // An INTEGER holding the non-negative value whose big-endian magnitude is `big_endian`:
  // leading zero octets dropped, one 0x00 put first when the top bit is set. Empty or
  // all zeros writes 0. Throws: `out_of_space`.
  void unsigned_integer(bytes big_endian);
  // An INTEGER holding `value`. Throws: `out_of_space`.
  void integer(std::uint64_t value);
  // A BOOLEAN: 0xff for true. Throws: `out_of_space`.
  void boolean(bool value);
  // NULL. Throws: `out_of_space`.
  void null();
  // An OBJECT IDENTIFIER of the content octets `content` (as detail/oids.hpp holds them).
  // Throws: `out_of_space`.
  void oid(bytes content);
  // A BIT STRING of `data`, its last `unused_bits` (0 to 7) bits unused and given as
  // zero by the caller. Throws: `out_of_space`.
  void bits(bytes data, std::uint8_t unused_bits = 0);
  // An OCTET STRING. Throws: `out_of_space`.
  void octets(bytes data);
  // The time `at` (seconds since 1970, UTC) as RFC 5280 4.1.2.5 requires: UTCTime for
  // the years 1950 to 2049, GeneralizedTime for the others, both to the second with 'Z'.
  // Throws: `invalid_argument` for a time before year 0 or after 9999-12-31T23:59:59Z;
  // `out_of_space`.
  void time(seconds at);

  // Appends `der`, one or more elements already encoded (the caller's DER, written as
  // is). Throws: `out_of_space`.
  void encoded(bytes der);
  // Counts the next `count` octets of `out`, which the caller put there, as written (an
  // element built in place, then wrapped). Throws: `out_of_space` past the end.
  void advance(std::size_t count) { (void)reserve(count); }

  // What has been written: the elements, in order.
  [[nodiscard]] bytes written() const noexcept { return {out_.data(), pos_}; }
  [[nodiscard]] std::size_t size() const noexcept { return pos_; }

private:
  // `n` octets at the end, or out_of_space.
  std::byte* reserve(std::size_t n);
  void header(std::uint8_t tag, std::size_t length);

  std::span<std::byte> out_;
  std::size_t pos_ = 0; // octets written
};

// The octets a DER length of `length` takes (1 to 5).
constexpr std::size_t length_size(std::size_t length) noexcept {
  std::size_t extra = 0;
  if (length >= 0x80)
    for (std::size_t v = length; v != 0; v >>= 8)
      ++extra;
  return 1 + extra;
}

// The octets of an element with a low tag and `content` octets of value.
constexpr std::size_t element_size(std::size_t content) noexcept {
  return 1 + length_size(content) + content;
}

} // namespace vtr::x509::der
