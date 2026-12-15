// Text formatting of records, for the sinks that print (the console, the display's grid,
// a recording): the message template with each `{name}` replaced by its field's value.
//
//   signed, unsigned   decimal
//   real               as printf's "%g": six significant digits, trailing zeros removed,
//                      exponent form below 1e-4 and from 1e6; "nan", "inf", "-inf". The
//                      digits come from double arithmetic, so the sixth may be off by one
//                      at a rounding boundary.
//   bool               true, false
//   duration           "N ns" below 1 us, else three decimals truncated toward zero:
//                      "1.500 us", "12.034 ms", "3.000 s"; negative with a '-'
//   ipv4, ipv6         io::format's text (RFC 5952 for IPv6)
//   text               escaped (below), then "..." when the record truncated it
//
// Escaping: a field's text comes from outside (a request path, an SNI, a DNS name) and
// must not drive a terminal. Each byte below 0x20, 0x7F, each byte of a malformed UTF-8
// sequence (RFC 3629: overlong forms, surrogates, past U+10FFFF, a cut sequence), and
// each byte of a C1 control (U+0080 to U+009F) or a bidirectional override (U+200E,
// U+200F, U+202A to U+202E, U+2066 to U+2069) is written as `\xNN`, and so is a backslash
// (`\x5c`), so the escaping is reversible: every `\` in a field's output starts an escape,
// and a peer's text `\x1b` reads `\x5cx1b`, never like an escaped ESC. Other text,
// well-formed UTF-8 included, is written as is. The template itself is the program's,
// and is not escaped.
//
// An output is any type with `void write(std::string_view) noexcept`.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/io/address.hpp>
#include <vtr/log/record.hpp>

namespace vtr::log {

// Where formatted text goes.
template <class O>
concept text_out = requires(O& o, std::string_view s) {
  { o.write(s) } noexcept;
};

// An output into a caller's buffer: keeps what fits and counts the rest.
class buffer_out {
public:
  // `out` must outlive this.
  explicit buffer_out(std::span<char> out) noexcept : out_(out) {}
  void write(std::string_view piece) noexcept {
    for (const char c : piece) {
      if (used_ < out_.size())
        out_[used_++] = c;
      else
        ++lost_;
    }
  }
  [[nodiscard]] std::string_view text() const noexcept { return {out_.data(), used_}; }
  [[nodiscard]] std::size_t lost() const noexcept { return lost_; } // bytes that did not fit

private:
  std::span<char> out_;
  std::size_t used_ = 0;
  std::size_t lost_ = 0;
};

// Writes `value` in decimal.
template <text_out O>
void write_unsigned(O& out, std::uint64_t value) noexcept {
  char digits[20];
  std::size_t n = 0;
  do {
    digits[sizeof(digits) - 1 - n++] = static_cast<char>('0' + value % 10);
    value /= 10;
  } while (value != 0);
  out.write(std::string_view(digits + sizeof(digits) - n, n));
}

template <text_out O>
void write_signed(O& out, std::int64_t value) noexcept {
  if (value < 0) {
    out.write("-");
    write_unsigned(out, 0 - static_cast<std::uint64_t>(value));
  } else {
    write_unsigned(out, static_cast<std::uint64_t>(value));
  }
}

// Writes `value` as the header comment's `real`.
template <text_out O>
void write_real(O& out, double value) noexcept;

// Writes `ns` nanoseconds as the header comment's `duration`.
template <text_out O>
void write_duration(O& out, std::int64_t ns) noexcept;

// Writes `text` escaped as the header comment says.
template <text_out O>
void write_escaped(O& out, std::string_view text) noexcept;

// Writes one field's value.
template <text_out O>
void write_field(O& out, const field_view& field) noexcept;

// Writes `rec`'s message with its fields substituted.
template <text_out O>
void write_message(O& out, const record& rec) noexcept;

// `rec`'s message into `buf`; the text that fits (a recording's, a test's).
inline std::string_view format_message(const record& rec, std::span<char> buf) noexcept;

} // namespace vtr::log

#include <vtr/log/detail/text_impl.hpp>
