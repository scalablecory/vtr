// Builds sentences into a caller's buffer: `$`, the address, the fields, then `*hh<CR><LF>`
// with the checksum computed. Every character is checked against what a framer accepts,
// so a value cannot end the sentence early or start another (no CR, LF, '$', '!', '*' or
// ',' inside a field). The buffer's size is the length limit: 82 bytes for a sentence
// within NMEA 0183's maximum.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/charconv/integer.hpp>

#include <vtr/nmea/fields.hpp>
#include <vtr/nmea/framer.hpp>

namespace vtr::nmea {

enum class write_error : std::uint8_t {
  no_space,          // the sentence would not fit in the buffer
  invalid_character, // a character a framer would reject, or ',' inside a field
  bad_address,       // not upper-case letters and digits, empty, or set twice
  bad_start,         // the start delimiter is not '$' or '!'
  bad_value,         // a time out of range, or a decimal with more than 18 fraction digits
};

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(write_error why) noexcept {
  switch (why) {
  case write_error::no_space:
    return "the sentence is too long";
  case write_error::invalid_character:
    return "a character that a sentence cannot have";
  case write_error::bad_address:
    return "the sentence's name must be capital letters and digits, given once";
  case write_error::bad_start:
    return "a sentence begins with $ or !";
  case write_error::bad_value:
    return "a time that no clock shows, or a number with too many digits";
  }
  return "unknown error";
}

namespace detail {
// The integers a field takes.
template <class T>
concept field_integer =
    std::integral<T> && !std::same_as<T, char> && !std::same_as<T, bool> && sizeof(T) <= 8;

// What converts to `char` in silence but is no character. It asks for no integer type by
// name: whether `std::integral` holds for `__int128` depends on the compiler's options and
// on the standard library.
template <class T>
concept misleads_char = !field_integer<T> && !std::same_as<T, char> && !std::is_class_v<T> &&
                        !std::is_union_v<T> && std::convertible_to<T, char>;
} // namespace detail

// A field written as "0x" and upper-case hex digits ($PSTMSETPAR's masks).
struct hex_field {
  std::uint64_t value = 0;
};

class writer {
public:
  // Room kept for "*hh\r\n".
  static constexpr std::size_t trailer = 5;

  constexpr explicit writer(std::span<char> out, char start = '$') noexcept : out_(out) {
    if (!is_start_delimiter(start))
      err_ = write_error::bad_start;
    else
      put(start);
  }

  // The address ("GPRMC", "PSTMPPS"); must come first, once.
  constexpr writer& address(std::string_view a) noexcept {
    if (err_)
      return *this;
    if (has_address_ || a.empty()) {
      err_ = write_error::bad_address;
      return *this;
    }
    for (char c : a)
      if (!is_address_char(c)) {
        err_ = write_error::bad_address;
        return *this;
      }
    has_address_ = true;
    for (char c : a)
      put(c);
    return *this;
  }

  // A field of text, written as given ("" for an empty field).
  constexpr writer& field(std::string_view text) noexcept {
    if (!begin_field())
      return *this;
    for (char c : text) {
      if (!is_sentence_char(c) || c == ',') {
        err_ = write_error::invalid_character;
        return *this;
      }
      put(c);
    }
    return *this;
  }
  constexpr writer& field_empty() noexcept { return field(std::string_view{}); }

  constexpr writer& field(char c) noexcept { return field(std::string_view(&c, 1)); }

  // An integer of up to 64 bits in decimal ('-' for a negative one).
  template <detail::field_integer T>
  constexpr writer& field(T v) noexcept {
    if (!begin_field())
      return *this;
    if constexpr (std::is_signed_v<T>) {
      if (v < 0) {
        put('-');
        put_uint(~static_cast<std::uint64_t>(static_cast<std::int64_t>(v)) + 1);
        return *this;
      }
    }
    put_uint(static_cast<std::uint64_t>(v));
    return *this;
  }
  // A `double`, a `bool`, an enumeration or a compiler's 128-bit integer: without this each
  // would become the character of its value. Write a fraction as a `decimal`, the others as
  // an integer of up to 64 bits.
  template <detail::misleads_char T>
  writer& field(T) = delete;

  // A decimal with exactly its scale's fraction digits: {-5, 2} is "-0.05". A scale above
  // 18 (more than any parser here produces) is refused.
  constexpr writer& field(decimal d) noexcept {
    if (d.scale > decimal::max_digits) {
      if (!err_)
        err_ = write_error::bad_value;
      return *this;
    }
    if (!begin_field())
      return *this;
    const bool neg = d.units < 0;
    const std::uint64_t u =
        neg ? ~static_cast<std::uint64_t>(d.units) + 1 : static_cast<std::uint64_t>(d.units);
    std::uint64_t pow = 1;
    for (std::uint8_t s = 0; s < d.scale; ++s)
      pow *= 10;
    if (neg)
      put('-');
    put_uint(u / pow);
    if (d.scale > 0) {
      put('.');
      put_digits(u % pow, d.scale);
    }
    return *this;
  }

  // hhmmss with the time's fraction digits.
  constexpr writer& field(const utc_time& t) noexcept {
    if (t.hour > 23 || t.minute > 59 || t.second > 60 || t.fraction_digits > 9 ||
        t.fraction >= pow10(t.fraction_digits)) {
      if (!err_)
        err_ = write_error::bad_value;
      return *this;
    }
    if (!begin_field())
      return *this;
    put_digits(t.hour, 2);
    put_digits(t.minute, 2);
    put_digits(t.second, 2);
    if (t.fraction_digits > 0) {
      put('.');
      put_digits(t.fraction, t.fraction_digits);
    }
    return *this;
  }

  constexpr writer& field(hex_field h) noexcept {
    if (!begin_field())
      return *this;
    put('0');
    put('x');
    int shift = 60;
    while (shift > 0 && ((h.value >> shift) & 0xf) == 0)
      shift -= 4;
    for (; shift >= 0; shift -= 4)
      put("0123456789ABCDEF"[(h.value >> shift) & 0xf]);
    return *this;
  }

  // Appends "*hh\r\n" and returns the whole sentence. The writer is finished afterwards.
  constexpr std::expected<std::string_view, write_error> finish() noexcept {
    if (!err_ && !has_address_)
      err_ = write_error::bad_address;
    if (err_)
      return std::unexpected(*err_);
    if (finished_)
      return std::string_view(out_.data(), len_);
    const std::uint8_t sum = checksum(std::string_view(out_.data() + 1, len_ - 1));
    // put() keeps `trailer` bytes free, so these always fit.
    out_[len_++] = '*';
    out_[len_++] = "0123456789ABCDEF"[sum >> 4];
    out_[len_++] = "0123456789ABCDEF"[sum & 0xf];
    out_[len_++] = '\r';
    out_[len_++] = '\n';
    finished_ = true;
    return std::string_view(out_.data(), len_);
  }

  constexpr bool ok() const noexcept { return !err_; }

private:
  constexpr bool begin_field() noexcept {
    if (!err_ && !has_address_)
      err_ = write_error::bad_address;
    if (!err_ && finished_)
      err_ = write_error::no_space;
    if (err_)
      return false;
    put(',');
    return !err_;
  }
  constexpr void put(char c) noexcept {
    if (err_)
      return;
    if (len_ + 1 + trailer > out_.size()) {
      err_ = write_error::no_space;
      return;
    }
    out_[len_++] = c;
  }
  constexpr void put_uint(std::uint64_t v) noexcept { put_digits(v, 1); }
  // `v` with at least `n` digits (1 <= n <= 19), leading zeros first; every caller's `v`
  // has at most `n`, so the field is exactly `n` wide.
  constexpr void put_digits(std::uint64_t v, std::uint8_t n) noexcept {
    char tmp[charconv::max_integer_chars<std::uint64_t>] = {};
    const std::size_t length = charconv::format_integer(v, tmp, n);
    for (std::size_t i = 0; i < length; ++i)
      put(tmp[i]);
  }
  static constexpr std::uint64_t pow10(std::uint8_t n) noexcept {
    std::uint64_t p = 1;
    for (std::uint8_t i = 0; i < n; ++i)
      p *= 10;
    return p;
  }

  std::span<char> out_;
  std::size_t len_ = 0;
  std::optional<write_error> err_;
  bool has_address_ = false;
  bool finished_ = false;
};

} // namespace vtr::nmea
