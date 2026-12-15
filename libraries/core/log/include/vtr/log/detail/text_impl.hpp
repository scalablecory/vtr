// The bodies of vtr/log/text.hpp (which holds the contracts).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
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
void write_real(O& out, double v) noexcept {
  if (v != v) {
    out.write("nan");
    return;
  }
  if (v < 0 || (v == 0 && __builtin_signbit(v))) {
    out.write("-");
    v = -v;
  }
  if (v > __DBL_MAX__) {
    out.write("inf");
    return;
  }
  if (v == 0) {
    out.write("0");
    return;
  }
  // Scale into [1e5, 1e6): six significant digits, times 10^exp.
  int exp = 0;
  double m = v;
  while (m >= 1e6) {
    m /= 10;
    ++exp;
  }
  while (m < 1e5) {
    m *= 10;
    --exp;
  }
  auto digits = static_cast<std::uint64_t>(m + 0.5);
  if (digits == 1000000) {
    digits = 100000;
    ++exp;
  }
  const int lead = exp + 5; // the decimal exponent of the first digit
  char d[6];
  for (int k = 5; k >= 0; --k) {
    d[k] = static_cast<char>('0' + digits % 10);
    digits /= 10;
  }
  int last = 5; // the last digit kept: trailing zeros go
  while (last > 0 && d[last] == '0')
    --last;
  if (lead >= -4 && lead < 6) {
    if (lead < 0) {
      out.write("0.");
      for (int k = -1; k > lead; --k)
        out.write("0");
      out.write(std::string_view(d, static_cast<std::size_t>(last + 1)));
      return;
    }
    out.write(std::string_view(d, static_cast<std::size_t>(lead + 1)));
    if (last > lead) {
      out.write(".");
      out.write(std::string_view(d + lead + 1, static_cast<std::size_t>(last - lead)));
    }
    return;
  }
  out.write(std::string_view(d, 1));
  if (last > 0) {
    out.write(".");
    out.write(std::string_view(d + 1, static_cast<std::size_t>(last)));
  }
  out.write(lead < 0 ? "e-" : "e+");
  const int mag = lead < 0 ? -lead : lead;
  if (mag < 10)
    out.write("0");
  write_unsigned(out, static_cast<std::uint64_t>(mag));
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
