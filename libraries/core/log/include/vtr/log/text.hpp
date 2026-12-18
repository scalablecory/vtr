// Text formatting of records, for the sinks that print (the console, the display's grid,
// a recording): the message template with each `{name}` replaced by its field's value.
//
//   signed, unsigned   decimal
//   real               the shortest text that reads back to the same double, as
//                      std::to_chars writes it (`charconv::format_double`: "0.1",
//                      "1e+22", "-0"); "nan", "inf", "-inf"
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
// An output is any type with `void write(std::string_view) noexcept`; `text_target` is one
// chosen at run time.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>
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

// An output chosen at run time: an object and the function that writes to it. Formatters
// over it (console_sink, write_message) are instantiated once for every target it
// stands for, at an indirect call per piece written; two sinks with different targets
// that both use it share that code.
class text_target {
public:
  // `object` must outlive this. Not another text_target: that one is copied.
  template <text_out O>
    requires(!std::same_as<O, text_target>)
  explicit text_target(O& object) noexcept : object_(&object), write_(&write_to<O>) {}
  void write(std::string_view piece) noexcept { write_(object_, piece); }

private:
  template <class O>
  static void write_to(void* object, std::string_view piece) noexcept {
    static_cast<O*>(object)->write(piece);
  }
  void* object_;                                    // the target, an `O`
  void (*write_)(void*, std::string_view) noexcept; // write_to<O>
};

// Writes `value` in decimal.
template <text_out O>
void write_unsigned(O& out, std::uint64_t value) noexcept {
  char digits[charconv::max_integer_chars<std::uint64_t>];
  out.write(std::string_view(digits, charconv::format_integer(value, digits)));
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
