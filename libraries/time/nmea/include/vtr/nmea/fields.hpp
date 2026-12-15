// Sentence structure and field values: the address (talker and sentence type, or the
// manufacturer of a proprietary sentence), the comma-separated fields (an empty field is
// significant: it means "no value"), and exact parsers for the value formats NMEA uses.
// No floating point: decimals keep their digits, times keep their fraction digits.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <vtr/charconv/integer.hpp>

#include <vtr/nmea/framer.hpp>

namespace vtr::nmea {

enum class errc : std::uint8_t {
  bad_address,    // not 5 upper-case letters or digits, or 'P' and fewer than 3 more
  wrong_sentence, // a decoder was given another sentence type
  too_few_fields, // a field the sentence requires is missing
  bad_value,      // a field's text is not in its format
  out_of_range,   // a field is in its format but its value is out of range
};

// A decoding failure and where: the 0-based field index after the address, or
// `address_field` for the address itself.
struct decode_error {
  static constexpr std::uint8_t address_field = 0xff;
  errc code = errc::bad_value;
  std::uint8_t field = address_field;
  friend constexpr bool operator==(const decode_error&, const decode_error&) = default;
};

template <class T>
using decoded = std::expected<T, decode_error>;

// A field value: absent when the field is empty, an error when it is malformed.
template <class T>
using field_value = std::expected<std::optional<T>, errc>;

// The comma-separated fields after the address. `size()` counts them: "GPXXX" has none,
// "GPXXX," one (empty), "GPXXX,a,,b" three.
class fields_view {
public:
  constexpr fields_view() noexcept = default;
  // `text` is what follows the address's comma; `present` is false when there was no
  // comma (no fields at all).
  constexpr fields_view(std::string_view text, bool present) noexcept
      : text_(text), present_(present) {}

  constexpr std::size_t size() const noexcept {
    if (!present_)
      return 0;
    std::size_t n = 1;
    for (char c : text_)
      n += c == ',' ? 1 : 0;
    return n;
  }

  // Field `i`, or an empty view past the end (check `size()` to tell the two apart).
  constexpr std::string_view operator[](std::size_t i) const noexcept {
    if (!present_)
      return {};
    std::string_view s = text_;
    for (;;) {
      const std::size_t comma = s.find(',');
      if (i == 0)
        return s.substr(0, comma);
      if (comma == std::string_view::npos)
        return {};
      s.remove_prefix(comma + 1);
      --i;
    }
  }

  constexpr std::string_view text() const noexcept { return text_; }
  constexpr bool present() const noexcept { return present_; }

private:
  std::string_view text_;
  bool present_ = false;
};

// Reads fields in order. `next()` past the last field returns an empty view and sets
// `exhausted()`; `index()` is the index of the next field.
class field_cursor {
public:
  constexpr explicit field_cursor(fields_view f) noexcept : rest_(f.text()), more_(f.present()) {}

  constexpr std::string_view next() noexcept {
    ++index_;
    if (!more_) {
      over_ = true;
      return {};
    }
    const std::size_t comma = rest_.find(',');
    if (comma == std::string_view::npos) {
      more_ = false;
      return rest_;
    }
    const std::string_view f = rest_.substr(0, comma);
    rest_.remove_prefix(comma + 1);
    return f;
  }
  constexpr bool exhausted() const noexcept { return over_; }
  constexpr bool has_more() const noexcept { return more_; }
  constexpr std::size_t index() const noexcept { return index_; }

private:
  std::string_view rest_;
  std::size_t index_ = 0;
  bool more_ = false;
  bool over_ = false;
};

// A sentence split into its address and fields. Views point into the sentence's storage.
struct parsed {
  char start = '$';
  std::string_view address;      // "GPRMC", "PSTMTG"
  std::string_view talker;       // "GP", "GN"; empty for a proprietary sentence
  std::string_view type;         // "RMC"; for a proprietary sentence what follows the
                                 // manufacturer ("TG" in "PSTMTG"), possibly empty
  std::string_view manufacturer; // "STM" in "PSTMTG"; empty for a standard sentence
  bool proprietary = false;
  fields_view fields;
};

constexpr bool is_address_char(char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// Splits a framed sentence. A standard address is a two-character talker and a
// three-character type; an address starting with 'P' is proprietary: 'P', a
// three-character manufacturer, then anything the manufacturer defines.
constexpr decoded<parsed> parse(const sentence& s) noexcept {
  parsed p;
  p.start = s.start;
  const std::size_t comma = s.body.find(',');
  p.address = s.body.substr(0, comma);
  if (comma != std::string_view::npos)
    p.fields = fields_view(s.body.substr(comma + 1), true);
  for (char c : p.address)
    if (!is_address_char(c))
      return std::unexpected(decode_error{errc::bad_address});
  if (!p.address.empty() && p.address[0] == 'P') {
    if (p.address.size() < 4)
      return std::unexpected(decode_error{errc::bad_address});
    p.proprietary = true;
    p.manufacturer = p.address.substr(1, 3);
    p.type = p.address.substr(4);
    return p;
  }
  if (p.address.size() != 5)
    return std::unexpected(decode_error{errc::bad_address});
  p.talker = p.address.substr(0, 2);
  p.type = p.address.substr(2);
  return p;
}

// ---- Values ----

// An exact decimal: units / 10^scale. "545.4" is {5454, 1}; "-0.031" is {-31, 3}.
// Equality is of the representation ("1.0" and "1.00" differ); `same_value` compares
// values.
struct decimal {
  std::int64_t units = 0;
  std::uint8_t scale = 0;

  static constexpr std::uint8_t max_digits = 18; // every 18-digit value fits in int64

  friend constexpr bool operator==(const decimal&, const decimal&) = default;

  // The value with `to` fraction digits: exact when `to >= scale` (nullopt if it would
  // not fit in int64), otherwise rounded half away from zero.
  constexpr std::optional<std::int64_t> at_scale(std::uint8_t to) const noexcept {
    if (to >= scale) {
      std::int64_t v = units;
      for (std::uint8_t s = scale; s < to; ++s) {
        if (v > INT64_MAX / 10 || v < INT64_MIN / 10)
          return std::nullopt;
        v *= 10;
      }
      return v;
    }
    std::int64_t div = 1;
    for (std::uint8_t s = to; s < scale; ++s)
      div *= 10; // scale <= max_digits, so no overflow
    // Division truncates toward zero and the remainder takes the sign of `units`.
    const std::int64_t q = units / div;
    const std::int64_t r = units % div;
    const std::int64_t half = div / 2; // div is a power of ten >= 10
    if (r >= half)
      return q + 1;
    if (r <= -half)
      return q - 1;
    return q;
  }
};

constexpr bool same_value(const decimal& a, const decimal& b) noexcept {
  const std::uint8_t s = a.scale > b.scale ? a.scale : b.scale;
  const auto x = a.at_scale(s);
  const auto y = b.at_scale(s);
  return x && y && *x == *y;
}

// Time of day, UTC: hour, minute, second (60 in a leap second) and a decimal fraction of
// a second with its digit count kept ("123519.50" has fraction 50, 2 digits).
struct utc_time {
  std::uint8_t hour = 0;
  std::uint8_t minute = 0;
  std::uint8_t second = 0;
  std::uint8_t fraction_digits = 0; // 0 to 9
  std::uint32_t fraction = 0;       // < 10^fraction_digits

  friend constexpr bool operator==(const utc_time&, const utc_time&) = default;

  constexpr std::uint32_t nanoseconds() const noexcept {
    std::uint32_t v = fraction;
    for (std::uint8_t d = fraction_digits; d < 9; ++d)
      v *= 10;
    return v;
  }
  constexpr std::uint32_t second_of_day() const noexcept {
    return hour * 3600u + minute * 60u + second;
  }
};

// A calendar date with a full year (ZDA).
struct civil_date {
  std::uint16_t year = 0;
  std::uint8_t month = 0;
  std::uint8_t day = 0;
  friend constexpr bool operator==(const civil_date&, const civil_date&) = default;
};

// RMC's ddmmyy date: the century is not sent. `in_century_from(first)` places the year in
// [first, first + 99]; a receiver's firmware date or a ZDA tells which century applies.
struct short_date {
  std::uint8_t day = 0;
  std::uint8_t month = 0;
  std::uint8_t year = 0; // 0 to 99
  friend constexpr bool operator==(const short_date&, const short_date&) = default;

  constexpr civil_date in_century_from(std::uint16_t first) const noexcept {
    const unsigned base = first - first % 100u;
    unsigned y = base + year;
    if (y < first)
      y += 100;
    return civil_date{static_cast<std::uint16_t>(y), month, day};
  }
};

constexpr bool is_leap_year(unsigned y) noexcept {
  return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

constexpr unsigned days_in_month(unsigned year, unsigned month) noexcept {
  constexpr std::array<std::uint8_t, 12> d{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12)
    return 0;
  return month == 2 && is_leap_year(year) ? 29u : d[month - 1];
}

// A latitude or longitude kept as sent: degrees, decimal minutes, and the hemisphere.
struct coordinate {
  bool negative = false; // south or west
  std::uint16_t degrees = 0;
  decimal minutes; // 0 <= minutes < 60

  friend constexpr bool operator==(const coordinate&, const coordinate&) = default;

  // Signed degrees in units of 10^-9, rounded half away from zero (one division, so
  // rounded once).
  constexpr std::int64_t nanodegrees() const noexcept {
    std::int64_t n;
    const std::int64_t u = minutes.units; // >= 0
    if (minutes.scale <= 9) {
      std::int64_t scaled = u; // < 60 * 10^9 after scaling
      for (std::uint8_t s = minutes.scale; s < 9; ++s)
        scaled *= 10;
      n = (scaled + 30) / 60;
    } else {
      std::int64_t div = 60;
      for (std::uint8_t s = 9; s < minutes.scale; ++s)
        div *= 10;
      n = (u + div / 2) / div;
    }
    n += static_cast<std::int64_t>(degrees) * 1'000'000'000;
    return negative ? -n : n;
  }
};

namespace detail {
constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

// Exactly `n` digits at `s[at]`: the fixed-width parts of a time or date ("hhmmss"),
// read in place inside the field.
constexpr bool digits(std::string_view s, std::size_t at, std::size_t n, unsigned& out) noexcept {
  if (at + n > s.size())
    return false;
  unsigned v = 0;
  for (std::size_t i = at; i < at + n; ++i) {
    if (!is_digit(s[i]))
      return false;
    v = v * 10 + static_cast<unsigned>(s[i] - '0');
  }
  out = v;
  return true;
}
} // namespace detail

// A decimal number: optional '-', digits, optional '.' and digits; at least one digit,
// at most 18 in all. No '+', spaces or exponent. Read a digit at a time: the value is
// the digits on both sides of the dot as one exact integer, which no `charconv`
// conversion gives.
constexpr field_value<decimal> parse_decimal(std::string_view s) noexcept {
  if (s.empty())
    return std::nullopt;
  bool neg = false;
  std::size_t i = 0;
  if (s[0] == '-') {
    neg = true;
    i = 1;
  }
  std::int64_t v = 0;
  unsigned ndigits = 0;
  std::uint8_t scale = 0;
  bool dot = false;
  for (; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '.') {
      if (dot)
        return std::unexpected(errc::bad_value);
      dot = true;
      continue;
    }
    if (!detail::is_digit(c))
      return std::unexpected(errc::bad_value);
    if (++ndigits > decimal::max_digits)
      return std::unexpected(errc::out_of_range);
    v = v * 10 + (c - '0');
    if (dot)
      ++scale;
  }
  if (ndigits == 0)
    return std::unexpected(errc::bad_value);
  return decimal{neg ? -v : v, scale};
}

// An unsigned decimal integer of at most 9 digits, at most `max`.
constexpr field_value<std::uint32_t> parse_uint(std::string_view s,
                                                std::uint32_t max = 999'999'999) noexcept {
  if (s.empty())
    return std::nullopt;
  if (s.size() > 9)
    return std::unexpected(errc::out_of_range);
  const auto v = charconv::to_integer<std::uint32_t>(s); // nine digits always fit
  if (!v.has_value())
    return std::unexpected(errc::bad_value);
  if (*v > max)
    return std::unexpected(errc::out_of_range);
  return *v;
}

// An unsigned decimal integer of at most 18 digits.
constexpr field_value<std::uint64_t> parse_uint64(std::string_view s) noexcept {
  if (s.empty())
    return std::nullopt;
  if (s.size() > 18)
    return std::unexpected(errc::out_of_range);
  const auto v = charconv::to_integer<std::uint64_t>(s); // eighteen digits always fit
  if (!v.has_value())
    return std::unexpected(errc::bad_value);
  return *v;
}

// A decimal number with an optional exponent ("5.191e-09", "1.5E-8", "2e3"), kept exact:
// the exponent moves the scale. Out of range when the result needs a scale above 18 or
// does not fit in int64.
constexpr field_value<decimal> parse_scientific(std::string_view s) noexcept {
  if (s.empty())
    return std::nullopt;
  std::size_t e = s.find_first_of("eE");
  const auto m = parse_decimal(s.substr(0, e));
  if (!m)
    return std::unexpected(m.error());
  if (!*m)
    return std::unexpected(errc::bad_value); // "e5": no mantissa
  decimal d = **m;
  if (e == std::string_view::npos)
    return d;
  std::string_view ex = s.substr(e + 1);
  bool neg = false;
  if (!ex.empty() && (ex[0] == '-' || ex[0] == '+')) {
    neg = ex[0] == '-';
    ex.remove_prefix(1);
  }
  if (ex.empty() || ex.size() > 3)
    return std::unexpected(ex.empty() ? errc::bad_value : errc::out_of_range);
  unsigned x = 0;
  if (!detail::digits(ex, 0, ex.size(), x))
    return std::unexpected(errc::bad_value);
  if (neg) {
    if (d.scale + x > decimal::max_digits)
      return std::unexpected(errc::out_of_range);
    d.scale = static_cast<std::uint8_t>(d.scale + x);
    return d;
  }
  // A positive exponent first uses up fraction digits, then multiplies.
  while (x > 0 && d.scale > 0) {
    --d.scale;
    --x;
  }
  const auto v = decimal{d.units, 0}.at_scale(static_cast<std::uint8_t>(x > 18 ? 19 : x));
  if (!v || x > 18)
    return std::unexpected(errc::out_of_range);
  return decimal{*v, d.scale};
}

// A signed decimal integer ('-' allowed) of at most 9 digits within [min, max].
constexpr field_value<std::int32_t> parse_int(std::string_view s, std::int32_t min,
                                              std::int32_t max) noexcept {
  if (s.empty())
    return std::nullopt;
  const bool neg = s[0] == '-';
  if (neg)
    s.remove_prefix(1);
  if (s.empty())
    return std::unexpected(errc::bad_value);
  const auto u = parse_uint(s);
  if (!u)
    return std::unexpected(u.error());
  const std::int64_t v = neg ? -static_cast<std::int64_t>(**u) : static_cast<std::int64_t>(**u);
  if (v < min || v > max)
    return std::unexpected(errc::out_of_range);
  return static_cast<std::int32_t>(v);
}

// A single hexadecimal digit (NMEA 4.10 system and signal IDs).
constexpr field_value<std::uint8_t> parse_hex_digit(std::string_view s) noexcept {
  if (s.empty())
    return std::nullopt;
  if (s.size() != 1 || hex_value(s[0]) < 0)
    return std::unexpected(errc::bad_value);
  return static_cast<std::uint8_t>(hex_value(s[0]));
}

// One character from `allowed`.
constexpr field_value<char> parse_char(std::string_view s, std::string_view allowed) noexcept {
  if (s.empty())
    return std::nullopt;
  if (s.size() != 1 || allowed.find(s[0]) == std::string_view::npos)
    return std::unexpected(errc::bad_value);
  return s[0];
}

// hhmmss with an optional fraction of 1 to 9 digits. Seconds up to 60 (a leap second).
constexpr field_value<utc_time> parse_time(std::string_view s) noexcept {
  if (s.empty())
    return std::nullopt;
  unsigned h = 0;
  unsigned m = 0;
  unsigned sec = 0;
  if (s.size() < 6 || !detail::digits(s, 0, 2, h) || !detail::digits(s, 2, 2, m) ||
      !detail::digits(s, 4, 2, sec))
    return std::unexpected(errc::bad_value);
  utc_time t;
  if (s.size() > 6) {
    if (s[6] != '.' || s.size() == 7)
      return std::unexpected(errc::bad_value);
    const std::size_t nd = s.size() - 7;
    if (nd > 9)
      return std::unexpected(errc::out_of_range);
    unsigned f = 0;
    if (!detail::digits(s, 7, nd, f))
      return std::unexpected(errc::bad_value);
    t.fraction = f;
    t.fraction_digits = static_cast<std::uint8_t>(nd);
  }
  if (h > 23 || m > 59 || sec > 60)
    return std::unexpected(errc::out_of_range);
  t.hour = static_cast<std::uint8_t>(h);
  t.minute = static_cast<std::uint8_t>(m);
  t.second = static_cast<std::uint8_t>(sec);
  return t;
}

// ddmmyy. February 29 is accepted in any year divisible by four (the century is unknown).
constexpr field_value<short_date> parse_short_date(std::string_view s) noexcept {
  if (s.empty())
    return std::nullopt;
  unsigned d = 0;
  unsigned m = 0;
  unsigned y = 0;
  if (s.size() != 6 || !detail::digits(s, 0, 2, d) || !detail::digits(s, 2, 2, m) ||
      !detail::digits(s, 4, 2, y))
    return std::unexpected(errc::bad_value);
  // 2000 stands for any year with the same remainder by four.
  if (m < 1 || m > 12 || d < 1 || d > days_in_month(2000 + y, m))
    return std::unexpected(errc::out_of_range);
  return short_date{static_cast<std::uint8_t>(d), static_cast<std::uint8_t>(m),
                    static_cast<std::uint8_t>(y)};
}

// A latitude ("ddmm.mmm" with N or S) or longitude ("dddmm.mmm" with E or W): exactly
// four or five integer digits, as NMEA 0183 writes them. Both fields empty: no value; one
// empty: an error.
constexpr field_value<coordinate>
parse_coordinate(std::string_view value, std::string_view hemisphere, bool longitude) noexcept {
  if (value.empty() && hemisphere.empty())
    return std::nullopt;
  if (value.empty() || hemisphere.size() != 1)
    return std::unexpected(errc::bad_value);
  const char pos = longitude ? 'E' : 'N';
  const char neg = longitude ? 'W' : 'S';
  if (hemisphere[0] != pos && hemisphere[0] != neg)
    return std::unexpected(errc::bad_value);
  const std::size_t int_digits = longitude ? 5 : 4;
  const std::size_t dot = value.find('.');
  if ((dot == std::string_view::npos ? value.size() : dot) != int_digits)
    return std::unexpected(errc::bad_value);
  if (value[0] == '-')
    return std::unexpected(errc::bad_value);
  const auto d = parse_decimal(value);
  if (!d)
    return std::unexpected(d.error());
  unsigned deg = 0;
  unsigned whole_min = 0;
  detail::digits(value, 0, int_digits - 2, deg);
  detail::digits(value, int_digits - 2, 2, whole_min);
  std::int64_t pow = 1;
  for (std::uint8_t s = 0; s < (*d)->scale; ++s)
    pow *= 10;
  coordinate c;
  c.negative = hemisphere[0] == neg;
  c.degrees = static_cast<std::uint16_t>(deg);
  c.minutes = decimal{(*d)->units - static_cast<std::int64_t>(deg) * 100 * pow, (*d)->scale};
  const unsigned limit = longitude ? 180 : 90;
  if (whole_min > 59 || deg > limit || (deg == limit && c.minutes.units != 0))
    return std::unexpected(errc::out_of_range);
  return c;
}

// Reads typed fields in order and keeps the first error with its field index. A decoder
// written with it (the standard sentences here, and proprietary ones such as ST's PSTM
// messages) reads like the sentence's field list.
class field_reader {
public:
  constexpr explicit field_reader(fields_view f) noexcept : cur_(f) {}

  // The next field's text, or empty past the end.
  constexpr std::string_view raw() noexcept { return cur_.next(); }

  // The next field parsed by `parse(text, args...)`. A field past the end counts as
  // empty; `require(n)` checks the count.
  template <class F, class... A>
  constexpr auto next(F parse, A... args) noexcept {
    const std::string_view text = cur_.next();
    auto r = parse(text, args...);
    using opt = typename decltype(r)::value_type;
    if (!r) {
      fail(r.error());
      return opt{};
    }
    return *r;
  }

  // Requires the field just read to be present (not empty).
  template <class T>
  constexpr T need(std::optional<T> v) noexcept {
    if (!v) {
      fail(errc::bad_value);
      return T{};
    }
    return *v;
  }

  // A unit field: empty or exactly `unit`.
  constexpr void unit(char u) noexcept {
    const std::string_view text = cur_.next();
    if (!text.empty() && (text.size() != 1 || text[0] != u))
      fail(errc::bad_value);
  }

  constexpr void fail(errc e) noexcept { fail_at(e, cur_.index() - 1); }
  constexpr void fail_at(errc e, std::size_t field) noexcept {
    if (!err_)
      // A field index past 0xfe (only in a sentence longer than 255 characters) is 0xfe,
      // so it never reads as the address.
      err_ = decode_error{e, static_cast<std::uint8_t>(field < 0xfe ? field : 0xfe)};
  }
  constexpr void fail_address(errc e) noexcept {
    if (!err_)
      err_ = decode_error{e, decode_error::address_field};
  }

  constexpr bool ok() const noexcept { return !err_; }
  constexpr const std::optional<decode_error>& error() const noexcept { return err_; }

  // The decoded value, or the first error.
  template <class T>
  constexpr decoded<T> result(T v) const noexcept {
    if (err_)
      return std::unexpected(*err_);
    return v;
  }
  constexpr std::size_t index() const noexcept { return cur_.index(); }
  constexpr bool has_more() const noexcept { return cur_.has_more(); }

private:
  field_cursor cur_;
  std::optional<decode_error> err_;
};

// Fails with too_few_fields unless the sentence has at least `n` fields.
constexpr bool require_fields(const parsed& p, std::size_t n, field_reader& r) noexcept {
  if (p.fields.size() >= n)
    return true;
  r.fail_at(errc::too_few_fields, p.fields.size());
  return false;
}

} // namespace vtr::nmea
