// The bodies of vtr/log/text.hpp (which holds the contracts).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/charconv/floating.hpp>
#include <vtr/io/address.hpp>
#include <vtr/log/record.hpp>
#include <vtr/log/text.hpp>

namespace vtr::log {

namespace detail {

inline constexpr char hex_digits[] = "0123456789abcdef";

template <text_out O>
void write_byte_escape(O& out, unsigned char b) noexcept {
  const char e[4] = {'\\', 'x', hex_digits[b >> 4], hex_digits[b & 15]};
  out.write(std::string_view(e, 4));
}

// The length of the well-formed UTF-8 sequence at the start of `s` (RFC 3629 section 4),
// and its code point; 0 when the first byte does not start one.
constexpr std::size_t utf8_sequence(std::string_view s, std::uint32_t& out_cp) noexcept {
  const auto b0 = static_cast<unsigned char>(s[0]);
  std::size_t len = 0;
  std::uint32_t cp = 0;
  std::uint32_t min = 0;
  if (b0 >= 0xc2 && b0 <= 0xdf) {
    len = 2;
    cp = b0 & 0x1fu;
    min = 0x80;
  } else if (b0 >= 0xe0 && b0 <= 0xef) {
    len = 3;
    cp = b0 & 0x0fu;
    min = 0x800;
  } else if (b0 >= 0xf0 && b0 <= 0xf4) {
    len = 4;
    cp = b0 & 0x07u;
    min = 0x10000;
  } else {
    return 0;
  }
  if (s.size() < len)
    return 0;
  for (std::size_t i = 1; i < len; ++i) {
    const auto b = static_cast<unsigned char>(s[i]);
    if ((b & 0xc0) != 0x80)
      return 0;
    cp = (cp << 6) | (b & 0x3fu);
  }
  if (cp < min || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
    return 0;
  out_cp = cp;
  return len;
}

// Code points the escaping writes as bytes although well-formed: C1 controls and the
// bidirectional marks and overrides, which could reorder what a terminal shows.
constexpr bool escaped_code_point(std::uint32_t cp) noexcept {
  return (cp >= 0x80 && cp <= 0x9f) || cp == 0x200e || cp == 0x200f ||
         (cp >= 0x202a && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069);
}

} // namespace detail

template <text_out O>
void write_escaped(O& out, std::string_view s) noexcept {
  std::size_t plain = 0; // start of the run not yet written
  std::size_t i = 0;
  while (i < s.size()) {
    const auto b = static_cast<unsigned char>(s[i]);
    if (b >= 0x20 && b < 0x7f && b != '\\') {
      ++i;
      continue;
    }
    std::uint32_t cp = 0;
    const std::size_t len = b >= 0x80 ? detail::utf8_sequence(s.substr(i), cp) : 0;
    if (len != 0 && !detail::escaped_code_point(cp)) {
      i += len;
      continue;
    }
    out.write(s.substr(plain, i - plain));
    const std::size_t bad = len != 0 ? len : 1; // an escaped code point: all its bytes
    for (std::size_t k = 0; k < bad; ++k)
      detail::write_byte_escape(out, static_cast<unsigned char>(s[i + k]));
    i += bad;
    plain = i;
  }
  out.write(s.substr(plain));
}

template <text_out O>
void write_real(O& out, double value) noexcept {
  if (value != value) {
    out.write("nan");
    return;
  }
  if (value > __DBL_MAX__ || value < -__DBL_MAX__) {
    out.write(value < 0 ? "-inf" : "inf");
    return;
  }
  char text[charconv::max_double_chars];
  out.write(std::string_view(text, charconv::format_double(value, text)));
}

template <text_out O>
void write_duration(O& out, std::int64_t ns) noexcept {
  std::uint64_t mag = static_cast<std::uint64_t>(ns);
  if (ns < 0) {
    out.write("-");
    mag = 0 - mag;
  }
  if (mag < 1000) {
    write_unsigned(out, mag);
    out.write(" ns");
    return;
  }
  // The unit, and its size in nanoseconds over 1000: three decimals of it.
  std::uint64_t per = 1; // nanoseconds per thousandth of the unit
  const char* unit = " us";
  if (mag >= 1'000'000'000) {
    per = 1'000'000;
    unit = " s";
  } else if (mag >= 1'000'000) {
    per = 1'000;
    unit = " ms";
  }
  const std::uint64_t thousandths = mag / per;
  write_unsigned(out, thousandths / 1000);
  // The fraction is always three digits after the dot: a fixed-width field, in place.
  const auto frac = static_cast<unsigned>(thousandths % 1000);
  const char f[4] = {'.', static_cast<char>('0' + frac / 100),
                     static_cast<char>('0' + frac / 10 % 10), static_cast<char>('0' + frac % 10)};
  out.write(std::string_view(f, 4));
  out.write(unit);
}

template <text_out O>
void write_field(O& out, const field_view& f) noexcept {
  switch (f.type) {
  case field_type::signed_int:
    write_signed(out, f.value.sint);
    break;
  case field_type::unsigned_int:
    write_unsigned(out, f.value.uint);
    break;
  case field_type::real:
    write_real(out, f.value.real);
    break;
  case field_type::boolean:
    out.write(f.value.boolean ? "true" : "false");
    break;
  case field_type::duration:
    write_duration(out, f.value.ns);
    break;
  case field_type::ipv4: {
    char buf[15];
    out.write(std::string_view(buf, io::format(io::ipv4_address{f.value.v4}, buf)));
    break;
  }
  case field_type::ipv6: {
    char buf[45];
    io::ipv6_address a;
    a.bytes = f.value.v6;
    out.write(std::string_view(buf, io::format(a, buf)));
    break;
  }
  case field_type::text:
    write_escaped(out, f.text);
    if (f.truncated)
      out.write("...");
    break;
  case field_type::none:
    break;
  }
}

template <text_out O>
void write_message(O& out, const record& r) noexcept {
  const std::string_view t = r.message();
  std::size_t field = 0;
  std::size_t plain = 0;
  std::size_t i = 0;
  // The template was parsed when it compiled: braces are doubled or close a placeholder.
  while (i < t.size()) {
    if (t[i] != '{' && t[i] != '}') {
      ++i;
      continue;
    }
    out.write(t.substr(plain, i - plain));
    if (i + 1 < t.size() && t[i + 1] == t[i]) {
      out.write(t.substr(i, 1));
      i += 2;
    } else {
      const std::size_t close = t.find('}', i);
      if (field < r.field_count())
        write_field(out, r.field(field));
      ++field;
      i = close == std::string_view::npos ? t.size() : close + 1;
    }
    plain = i;
  }
  out.write(t.substr(plain));
}

inline std::string_view format_message(const record& r, std::span<char> buf) noexcept {
  buffer_out out(buf);
  write_message(out, r);
  return out.text();
}

} // namespace vtr::log
