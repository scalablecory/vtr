#include <vtr/x509/der.hpp>

namespace vtr::x509::der {

namespace {

std::uint8_t u8(std::byte b) { return static_cast<std::uint8_t>(b); }

bool is_constructed(std::uint8_t t) { return (t & tag::constructed) != 0; }

// Two decimal digits at p: UTCTime and GeneralizedTime are fixed-width fields
// (RFC 5280 4.1.2.5.1, 4.1.2.5.2), read in place.
int two_digits(bytes c, std::size_t p) {
  const auto a = u8(c[p]), b = u8(c[p + 1]);
  if (a < '0' || a > '9' || b < '0' || b > '9')
    return -1;
  return (a - '0') * 10 + (b - '0');
}

bool leap(std::int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

} // namespace

result<element> reader::next() {
  if (in_.empty())
    return std::unexpected(error::truncated);
  const std::uint8_t t = u8(in_[0]);
  if ((t & 0x1f) == 0x1f) // high-tag-number form: nothing in a certificate needs it
    return std::unexpected(error::bad_tag);
  if (in_.size() < 2)
    return std::unexpected(error::truncated);
  const std::uint8_t first = u8(in_[1]);
  std::size_t header = 2;
  std::uint64_t len = first;
  if (first == 0x80) // indefinite form (BER only)
    return std::unexpected(error::bad_length);
  if (first > 0x80) {
    const std::size_t n = first & 0x7f;
    if (n > 4) // longer than any certificate, and 0xff is reserved
      return std::unexpected(error::bad_length);
    if (in_.size() < 2 + n)
      return std::unexpected(error::truncated);
    if (u8(in_[2]) == 0) // a leading zero octet: not the fewest octets
      return std::unexpected(error::bad_length);
    len = 0;
    for (std::size_t i = 0; i < n; ++i)
      len = (len << 8) | u8(in_[2 + i]);
    if (len < 0x80) // fits the short form
      return std::unexpected(error::bad_length);
    header += n;
  }
  if (len > in_.size() - header)
    return std::unexpected(error::truncated);
  const auto size = static_cast<std::size_t>(len);
  element e{t, in_.subspan(header, size), in_.first(header + size)};
  in_ = in_.subspan(header + size);
  return e;
}

result<element> reader::read(std::uint8_t t) {
  if (in_.empty())
    return std::unexpected(error::truncated);
  if (u8(in_[0]) != t)
    return std::unexpected(error::unexpected_tag);
  return next();
}

result<reader> reader::enter(std::uint8_t t) {
  if (!is_constructed(t))
    return std::unexpected(error::bad_tag);
  auto e = read(t);
  if (!e)
    return std::unexpected(e.error());
  return reader{e->content};
}

result<void> reader::finish() const {
  if (!in_.empty())
    return std::unexpected(error::trailing_data);
  return {};
}

result<void> check_integer(bytes c) {
  if (c.empty())
    return std::unexpected(error::bad_integer);
  if (c.size() > 1) {
    const auto a = u8(c[0]), b = u8(c[1]);
    if ((a == 0x00 && b < 0x80) || (a == 0xff && b >= 0x80))
      return std::unexpected(error::bad_integer);
  }
  return {};
}

result<bytes> reader::integer() {
  auto e = read(tag::integer);
  if (!e)
    return std::unexpected(e.error());
  if (auto ok = check_integer(e->content); !ok)
    return std::unexpected(ok.error());
  return e->content;
}

result<std::uint64_t> to_u64(bytes c) {
  if (auto ok = check_integer(c); !ok)
    return std::unexpected(ok.error());
  if (u8(c[0]) >= 0x80) // negative
    return std::unexpected(error::bad_integer);
  if (u8(c[0]) == 0)
    c = c.subspan(1);
  if (c.size() > 8)
    return std::unexpected(error::bad_integer);
  std::uint64_t v = 0;
  for (auto b : c)
    v = (v << 8) | u8(b);
  return v;
}

result<bool> reader::boolean() {
  auto e = read(tag::boolean);
  if (!e)
    return std::unexpected(e.error());
  if (e->content.size() != 1)
    return std::unexpected(error::bad_boolean);
  const auto v = u8(e->content[0]);
  if (v != 0x00 && v != 0xff) // DER: TRUE is all ones (X.690 11.1)
    return std::unexpected(error::bad_boolean);
  return v == 0xff;
}

result<void> reader::null() {
  auto e = read(tag::null);
  if (!e)
    return std::unexpected(e.error());
  if (!e->content.empty())
    return std::unexpected(error::bad_length);
  return {};
}

result<void> check_oid(bytes c) {
  if (c.empty())
    return std::unexpected(error::bad_oid);
  bool start = true;
  for (auto b : c) {
    if (start && u8(b) == 0x80) // a leading zero septet: not minimal
      return std::unexpected(error::bad_oid);
    start = (u8(b) & 0x80) == 0;
  }
  if (!start) // the last subidentifier is unterminated
    return std::unexpected(error::bad_oid);
  return {};
}

result<bytes> reader::oid() {
  auto e = read(tag::oid);
  if (!e)
    return std::unexpected(e.error());
  if (auto ok = check_oid(e->content); !ok)
    return std::unexpected(ok.error());
  return e->content;
}

result<bit_string> reader::bits() {
  auto e = read(tag::bit_string);
  if (!e)
    return std::unexpected(e.error());
  return decode_bit_string(e->content);
}

result<bit_string> decode_bit_string(bytes c) {
  if (c.empty())
    return std::unexpected(error::bad_bit_string);
  const auto unused = u8(c[0]);
  if (unused > 7 || (c.size() == 1 && unused != 0))
    return std::unexpected(error::bad_bit_string);
  if (unused != 0 && (u8(c.back()) & ((1u << unused) - 1)) != 0) // DER: unused bits are 0
    return std::unexpected(error::bad_bit_string);
  return bit_string{c.subspan(1), unused};
}

result<bytes> reader::octets() {
  auto e = read(tag::octet_string);
  if (!e)
    return std::unexpected(e.error());
  return e->content;
}

result<seconds> decode_time(std::uint8_t t, bytes c) {
  std::int64_t year;
  std::size_t p;
  if (t == tag::utc_time) {
    if (c.size() != 13)
      return std::unexpected(error::bad_time);
    const int yy = two_digits(c, 0);
    if (yy < 0)
      return std::unexpected(error::bad_time);
    year = yy < 50 ? 2000 + yy : 1900 + yy; // RFC 5280 4.1.2.5.1
    p = 2;
  } else if (t == tag::generalized_time) {
    if (c.size() != 15) // no fractional seconds (RFC 5280 4.1.2.5.2)
      return std::unexpected(error::bad_time);
    const int hi = two_digits(c, 0), lo = two_digits(c, 2);
    if (hi < 0 || lo < 0)
      return std::unexpected(error::bad_time);
    year = hi * 100 + lo;
    p = 4;
  } else {
    return std::unexpected(error::unexpected_tag);
  }
  if (u8(c[c.size() - 1]) != 'Z')
    return std::unexpected(error::bad_time);
  const int mon = two_digits(c, p), day = two_digits(c, p + 2), hour = two_digits(c, p + 4),
            min = two_digits(c, p + 6), sec = two_digits(c, p + 8);
  if (mon < 1 || mon > 12 || day < 1 || hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 ||
      sec > 59)
    return std::unexpected(error::bad_time);
  static constexpr int month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const int last = month_days[mon - 1] + (mon == 2 && leap(year) ? 1 : 0);
  if (day > last)
    return std::unexpected(error::bad_time);
  const auto days = days_from_civil(year, static_cast<unsigned>(mon), static_cast<unsigned>(day));
  return days * 86400 + hour * 3600 + min * 60 + sec;
}

result<seconds> reader::time() {
  const int t = peek();
  if (t != tag::utc_time && t != tag::generalized_time)
    return std::unexpected(t < 0 ? error::truncated : error::unexpected_tag);
  auto e = next();
  if (!e)
    return std::unexpected(e.error());
  return decode_time(e->tag, e->content);
}

} // namespace vtr::x509::der
