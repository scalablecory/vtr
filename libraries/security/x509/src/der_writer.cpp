#include <cstring>
#include <vtr/core/failure.hpp>
#include <vtr/x509/der_writer.hpp>

namespace vtr::x509::der {

namespace {

constexpr std::size_t max_length = 0xffffffff; // four length octets (der.hpp's limit)

// The civil date of a day count from 1970-01-01 (the inverse of days_from_civil).
struct civil {
  std::int64_t year;
  unsigned month, day;
};
civil civil_from_days(std::int64_t z) noexcept {
  z += 719468;
  const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const auto doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp < 10 ? mp + 3 : mp - 9;
  return {static_cast<std::int64_t>(yoe) + era * 400 + (m <= 2 ? 1 : 0), m, d};
}

// Two digits in place: the time's fields are fixed-width (RFC 5280 4.1.2.5).
void two_digits(char* at, unsigned v) noexcept {
  at[0] = static_cast<char>('0' + v / 10);
  at[1] = static_cast<char>('0' + v % 10);
}

} // namespace

std::byte* writer::reserve(std::size_t n) {
  if (n > out_.size() - pos_)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  std::byte* at = out_.data() + pos_;
  pos_ += n;
  return at;
}

void writer::header(std::uint8_t tag, std::size_t length) {
  if (length > max_length)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  const std::size_t n = length_size(length);
  std::byte* at = reserve(1 + n);
  at[0] = std::byte{tag};
  if (n == 1) {
    at[1] = static_cast<std::byte>(length);
    return;
  }
  at[1] = static_cast<std::byte>(0x80 | (n - 1));
  for (std::size_t i = 0; i + 1 < n; ++i)
    at[n - i] = static_cast<std::byte>(length >> (8 * i));
}

writer::mark writer::open(std::uint8_t tag) {
  std::byte* at = reserve(2);
  at[0] = std::byte{tag};
  at[1] = std::byte{0};
  return {pos_ - 1};
}

void writer::close(mark opened) {
  const mark m = opened;
  const std::size_t content = pos_ - (m.at + 1);
  if (content > max_length)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  const std::size_t n = length_size(content);
  if (n == 1) {
    out_[m.at] = static_cast<std::byte>(content);
    return;
  }
  (void)reserve(n - 1); // the content moves right by the extra length octets
  std::byte* const start = out_.data() + m.at + 1;
  std::memmove(start + (n - 1), start, content);
  out_[m.at] = static_cast<std::byte>(0x80 | (n - 1));
  for (std::size_t i = 0; i + 1 < n; ++i)
    out_[m.at + n - 1 - i] = static_cast<std::byte>(content >> (8 * i));
}

void writer::element(std::uint8_t tag, bytes content) {
  header(tag, content.size());
  if (!content.empty())
    std::memcpy(reserve(content.size()), content.data(), content.size());
}

void writer::unsigned_integer(bytes big_endian) {
  while (!big_endian.empty() && big_endian[0] == std::byte{0})
    big_endian = big_endian.subspan(1);
  if (big_endian.empty()) {
    const std::byte zero[] = {std::byte{0}};
    element(tag::integer, zero);
    return;
  }
  const bool pad = (static_cast<std::uint8_t>(big_endian[0]) & 0x80) != 0;
  header(tag::integer, big_endian.size() + (pad ? 1 : 0));
  if (pad)
    *reserve(1) = std::byte{0};
  std::memcpy(reserve(big_endian.size()), big_endian.data(), big_endian.size());
}

void writer::integer(std::uint64_t value) {
  std::byte be[8];
  for (std::size_t i = 0; i < 8; ++i)
    be[i] = static_cast<std::byte>(value >> (8 * (7 - i)));
  unsigned_integer(be);
}

void writer::boolean(bool value) {
  const std::byte v[] = {value ? std::byte{0xff} : std::byte{0}};
  element(tag::boolean, v);
}

void writer::null() { element(tag::null, {}); }

void writer::oid(bytes content) { element(tag::oid, content); }

void writer::bits(bytes data, std::uint8_t unused_bits) {
  header(tag::bit_string, data.size() + 1);
  *reserve(1) = std::byte{unused_bits};
  if (!data.empty())
    std::memcpy(reserve(data.size()), data.data(), data.size());
}

void writer::octets(bytes data) { element(tag::octet_string, data); }

void writer::encoded(bytes der) {
  if (!der.empty())
    std::memcpy(reserve(der.size()), der.data(), der.size());
}

void writer::time(seconds at) {
  const seconds t = at;
  constexpr seconds day = 86400;
  const std::int64_t first = days_from_civil(0, 1, 1) * day;
  const std::int64_t last = days_from_civil(10000, 1, 1) * day - 1;
  if (t < first || t > last)
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  std::int64_t days = t / day;
  std::int64_t rest = t % day;
  if (rest < 0) {
    rest += day;
    --days;
  }
  const civil c = civil_from_days(days);
  const auto secs = static_cast<unsigned>(rest);
  char text[15];
  std::size_t p = 0;
  const bool utc = c.year >= 1950 && c.year <= 2049;
  const auto year = static_cast<unsigned>(c.year);
  if (!utc) {
    two_digits(text, year / 100);
    p = 2;
  }
  two_digits(text + p, year % 100);
  two_digits(text + p + 2, c.month);
  two_digits(text + p + 4, c.day);
  two_digits(text + p + 6, secs / 3600);
  two_digits(text + p + 8, secs / 60 % 60);
  two_digits(text + p + 10, secs % 60);
  text[p + 12] = 'Z';
  element(utc ? tag::utc_time : tag::generalized_time,
          std::as_bytes(std::span<const char>(text, p + 13)));
}

} // namespace vtr::x509::der
