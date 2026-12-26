// FAT names (Microsoft FAT specification, 2005, sections 6 and 7): short 8.3 names, long
// names in UTF-16, the short-name checksum, the numeric-tail short names made for long
// names, and the UTF-8 <-> UTF-16 conversions the API's UTF-8 names need.
//
// Case: a volume compares names by one of two rules, `all_letters` or `ascii_letters`. Short
// names are stored uppercase; NT's lowercase flags (0x08 base, 0x10 extension) are honoured when a
// short name is shown.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/upcase.hpp>

namespace vtr::fat {

inline constexpr std::size_t max_name_units = 255;     // UTF-16 code units in a long name
inline constexpr std::size_t max_name_bytes = 255 * 3; // its UTF-8 (BMP: 3 bytes a unit)

// A name as UTF-16 code units.
struct name16 {
  std::array<char16_t, max_name_units> units{};
  std::size_t size = 0;
  [[nodiscard]] std::u16string_view view() const noexcept { return {units.data(), size}; }
};

// The units of a UTF-8 text one after the other, without a buffer for them.
class utf16_reader {
public:
  constexpr explicit utf16_reader(std::string_view text) noexcept : rest_(text) {}
  // The next unit is in `out`. False at the end, and before a part that is malformed (overlong, a
  // surrogate, past U+10FFFF, truncated), which bad() tells apart.
  constexpr bool next(char16_t& out) noexcept {
    if (low_ != 0) {
      out = std::exchange(low_, u'\0');
      return true;
    }
    if (rest_.empty() || bad_)
      return false;
    const auto lead = static_cast<unsigned char>(rest_[0]);
    std::size_t bytes = 4;
    std::uint32_t point = lead & 0x07;
    if (lead < 0x80) {
      point = lead;
      bytes = 1;
    } else if ((lead & 0xe0) == 0xc0) {
      point = lead & 0x1f;
      bytes = 2;
    } else if ((lead & 0xf0) == 0xe0) {
      point = lead & 0x0f;
      bytes = 3;
    } else if ((lead & 0xf8) != 0xf0) {
      bad_ = true;
      return false;
    }
    bad_ = bytes > rest_.size();
    for (std::size_t k = 1; k < bytes && !bad_; ++k) {
      const auto more = static_cast<unsigned char>(rest_[k]);
      bad_ = (more & 0xc0) != 0x80;
      point = (point << 6) | (more & 0x3f);
    }
    constexpr std::uint32_t least[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (bad_ || point < least[bytes] || point > 0x10ffff || (point >= 0xd800 && point <= 0xdfff)) {
      bad_ = true;
      return false;
    }
    rest_.remove_prefix(bytes);
    out = static_cast<char16_t>(point);
    if (point >= 0x10000) {
      out = static_cast<char16_t>(0xd800 + ((point - 0x10000) >> 10));
      low_ = static_cast<char16_t>(0xdc00 + (point & 0x3ff));
    }
    return true;
  }
  [[nodiscard]] constexpr bool bad() const noexcept { return bad_; }

private:
  std::string_view rest_;
  char16_t low_ = 0; // the second unit of the character just read
  bool bad_ = false;
};

// UTF-8 to UTF-16; false for malformed UTF-8 (utf16_reader) or more than max_name_units units.
constexpr bool to_utf16(std::string_view s, name16& out) noexcept {
  out.size = 0;
  utf16_reader from(s);
  for (char16_t unit = 0; from.next(unit);) {
    if (out.size == max_name_units)
      return false;
    out.units[out.size++] = unit;
  }
  return !from.bad();
}

// The units of a UTF-8 name, or 0 for one that no file can have: malformed, empty, too long.
constexpr std::size_t utf16_size(std::string_view name) noexcept {
  std::size_t size = 0;
  utf16_reader from(name);
  for (char16_t unit = 0; from.next(unit);)
    ++size;
  return from.bad() || size > max_name_units ? 0 : size;
}

// UTF-16 to UTF-8 into `out`; the byte count, or 0 for a malformed name (an unpaired
// surrogate) or one that does not fit.
constexpr std::size_t to_utf8(std::u16string_view s, std::span<char> out) noexcept {
  std::size_t o = 0;
  for (std::size_t i = 0; i < s.size(); ++i) {
    std::uint32_t cp = s[i];
    if (cp >= 0xd800 && cp <= 0xdbff) {
      if (i + 1 >= s.size() || s[i + 1] < 0xdc00 || s[i + 1] > 0xdfff)
        return 0;
      cp = 0x10000 + ((cp - 0xd800) << 10) + (s[++i] - 0xdc00);
    } else if (cp >= 0xdc00 && cp <= 0xdfff) {
      return 0;
    }
    const std::size_t n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (o + n > out.size())
      return 0;
    if (n == 1) {
      out[o++] = static_cast<char>(cp);
    } else if (n == 2) {
      out[o++] = static_cast<char>(0xc0 | (cp >> 6));
      out[o++] = static_cast<char>(0x80 | (cp & 0x3f));
    } else if (n == 3) {
      out[o++] = static_cast<char>(0xe0 | (cp >> 12));
      out[o++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
      out[o++] = static_cast<char>(0x80 | (cp & 0x3f));
    } else {
      out[o++] = static_cast<char>(0xf0 | (cp >> 18));
      out[o++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
      out[o++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
      out[o++] = static_cast<char>(0x80 | (cp & 0x3f));
    }
  }
  return o;
}

// Whether every surrogate among the units has its other half: to_utf8() refuses them otherwise.
constexpr bool well_formed(std::u16string_view units) noexcept {
  for (std::size_t i = 0; i < units.size(); ++i) {
    if (units[i] < 0xd800 || units[i] > 0xdfff)
      continue;
    if (units[i] > 0xdbff || i + 1 == units.size() || units[i + 1] < 0xdc00 ||
        units[i + 1] > 0xdfff)
      return false;
    ++i;
  }
  return true;
}

constexpr char16_t fold(char16_t c) noexcept {
  return c >= u'a' && c <= u'z' ? static_cast<char16_t>(c - 32) : c;
}

// Which letters are alike in the names of a volume (volume's last template argument).
//
// Every letter, by the table that Windows has (core/upcase.hpp, whose bytes it costs): `Été.txt`
// and `éTÉ.txt` are one file, as on other systems.
struct all_letters {
  static constexpr char16_t capital(char16_t unit) noexcept { return upcase(unit); }
};
// a to z only, for a program whose names have no others.
struct ascii_letters {
  static constexpr char16_t capital(char16_t unit) noexcept { return fold(unit); }
};

// Whether a name on the disk is `name` (UTF-8) in some spelling; `out_exact`: in this one.
template <class Letters>
constexpr bool same_name(std::u16string_view on_disk, std::string_view name,
                         bool& out_exact) noexcept {
  out_exact = true;
  utf16_reader from(name);
  char16_t unit = 0;
  for (const char16_t has : on_disk) {
    if (!from.next(unit) || Letters::capital(has) != Letters::capital(unit))
      return false;
    out_exact = out_exact && has == unit;
  }
  return !from.next(unit) && !from.bad();
}

// Whether `c` may appear in a long name (6.3: not a control character or one of
// " * / : < > ? \ |).
constexpr bool long_name_char(char16_t c) noexcept {
  if (c < 0x20 || c == 0x7f)
    return false;
  for (char16_t bad : u"\"*/:<>?\\|")
    if (bad != 0 && c == bad)
      return false;
  return true;
}
// A name the API accepts for a new entry: 1 to 255 units of long-name characters, not
// "." or "..", not ending in a space or a period (Windows would strip them).
constexpr bool valid_name(std::u16string_view n) noexcept {
  if (n.empty() || n.size() > max_name_units || n == u"." || n == u"..")
    return false;
  for (char16_t c : n)
    if (!long_name_char(c))
      return false;
  return n.back() != u' ' && n.back() != u'.';
}

// Whether `c` may appear in a short name (6.1): letters and digits, and
// $ % ' - _ @ ~ ` ! ( ) { } ^ # &, and bytes above 0x7F (OEM code page; we make none).
constexpr bool short_name_char(char16_t c) noexcept {
  if ((c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9'))
    return true;
  for (char16_t ok : u"$%'-_@~`!(){}^#&")
    if (ok != 0 && c == ok)
      return true;
  return false;
}

using short_name = std::array<std::uint8_t, 11>; // "NAME    EXT"

// The short name a long name is exactly (all uppercase, valid characters, a base of 1 to
// 8 and an extension of up to 3, one period at most): then no long-name entries are needed.
constexpr bool exact_short_name(std::u16string_view n, short_name& out) noexcept {
  out.fill(' ');
  std::size_t dot = n.size();
  for (std::size_t i = 0; i < n.size(); ++i)
    if (n[i] == u'.') {
      if (dot != n.size())
        return false;
      dot = i;
    }
  const std::size_t base = dot, ext = dot == n.size() ? 0 : n.size() - dot - 1;
  if (base == 0 || base > 8 || ext > 3 || (dot != n.size() && ext == 0))
    return false;
  for (std::size_t i = 0; i < base; ++i) {
    if (!short_name_char(n[i]))
      return false;
    out[i] = static_cast<std::uint8_t>(n[i]);
  }
  for (std::size_t i = 0; i < ext; ++i) {
    if (!short_name_char(n[dot + 1 + i]))
      return false;
    out[8 + i] = static_cast<std::uint8_t>(n[dot + 1 + i]);
  }
  return out[0] != 0xe5;
}

// The basis name for a long name (6.2 steps 1-7: uppercase, invalid characters as '_',
// spaces and leading periods removed, the base from before the last period cut to 8, the
// extension to 3). `lossy` is set when anything was changed or cut, which makes a numeric
// tail needed.
constexpr short_name basis_name(std::u16string_view n, bool& lossy) noexcept {
  short_name s;
  s.fill(' ');
  lossy = false;
  std::size_t last_dot = n.size();
  for (std::size_t i = n.size(); i > 0; --i)
    if (n[i - 1] == u'.') {
      last_dot = i - 1;
      break;
    }
  std::size_t start = 0;
  while (start < n.size() && n[start] == u'.') {
    ++start;
    lossy = true;
  }
  const auto put = [&](char16_t c, std::size_t& at, std::size_t limit) {
    if (c == u' ' || c == u'.') {
      lossy = true;
      return;
    }
    char16_t u = fold(c);
    if (!short_name_char(u)) {
      u = u'_';
      lossy = true;
    } else if (u != c) {
      lossy = true; // lowercase: the long name keeps the case
    }
    if (at == limit) {
      lossy = true;
      return;
    }
    s[at++] = static_cast<std::uint8_t>(u);
  };
  std::size_t at = 0;
  for (std::size_t i = start; i < (last_dot > start ? last_dot : n.size()); ++i)
    put(n[i], at, 8);
  if (at == 0) { // nothing usable in the base
    s[0] = '_';
    lossy = true;
  }
  if (last_dot > start && last_dot < n.size()) {
    std::size_t e = 8;
    for (std::size_t i = last_dot + 1; i < n.size(); ++i)
      put(n[i], e, 11);
  }
  return s;
}

// The basis name with a numeric tail ~k (6.2 step 8): the base cut so "~k" fits in 8.
// `k` has at most 7 digits (the caller tries up to 999999).
constexpr short_name with_tail(const short_name& basis, std::uint32_t k) noexcept {
  char digits[7]{};
  const std::size_t nd = charconv::format_integer(k, digits);
  short_name s = basis;
  std::size_t len = 0;
  while (len < 8 && s[len] != ' ')
    ++len;
  const std::size_t keep = len < 8 - 1 - nd ? len : 8 - 1 - nd;
  std::size_t at = keep;
  s[at++] = '~';
  for (std::size_t i = 0; i < nd; ++i)
    s[at++] = static_cast<std::uint8_t>(digits[i]);
  while (at < 8)
    s[at++] = ' ';
  return s;
}

// The checksum a long name's entries carry of their short name (7.2).
constexpr std::uint8_t short_name_checksum(const short_name& s) noexcept {
  std::uint8_t sum = 0;
  for (std::uint8_t c : s)
    sum = static_cast<std::uint8_t>(((sum & 1) ? 0x80 : 0) + (sum >> 1) + c);
  return sum;
}

// A short name as text ("NAME.EXT"), lowercased per the NT flags; the length.
constexpr std::size_t short_name_text(const short_name& s, std::uint8_t nt_flags,
                                      std::span<char> out) noexcept {
  std::size_t o = 0;
  const auto emit = [&](std::uint8_t c, bool lower) {
    if (o < out.size())
      out[o++] = static_cast<char>(lower && c >= 'A' && c <= 'Z' ? c + 32 : c);
  };
  std::size_t base = 8;
  while (base > 0 && s[base - 1] == ' ')
    --base;
  std::size_t ext = 3;
  while (ext > 0 && s[8 + ext - 1] == ' ')
    --ext;
  for (std::size_t i = 0; i < base; ++i)
    emit(i == 0 && s[0] == 0x05 ? 0xe5 : s[i], nt_flags & 0x08);
  if (ext) {
    emit('.', false);
    for (std::size_t i = 0; i < ext; ++i)
      emit(s[8 + i], nt_flags & 0x10);
  }
  return o;
}

namespace detail {
// What a new entry is written from.
struct new_name {
  short_name basis{};           // the short name, or with `long_units` the start of one with a tail
  std::uint16_t long_units = 0; // of the long name; 0: the short name says it all
};
// False for a name that no new entry may have.
constexpr bool plan_name(std::string_view name, new_name& out) noexcept {
  name16 units;
  if (!to_utf16(name, units) || !valid_name(units.view()))
    return false;
  bool lossy = false;
  out.long_units = 0;
  if (!exact_short_name(units.view(), out.basis)) {
    out.basis = basis_name(units.view(), lossy);
    out.long_units = static_cast<std::uint16_t>(units.size);
  }
  return true;
}

inline constexpr std::size_t units_a_part = 13; // of a long name in one slot
// Where they are in it (section 7).
inline constexpr std::uint8_t unit_places[units_a_part] = {1,  3,  5,  7,  9,  14, 16,
                                                           18, 20, 22, 24, 28, 30};
// Part `number` (from 0 on) of a name that plan_name() took: its units, 0 behind the last and
// then 0xFFFF.
constexpr std::array<char16_t, units_a_part> name_part(std::string_view name,
                                                       std::size_t number) noexcept {
  std::array<char16_t, units_a_part> part;
  part.fill(0xffff);
  utf16_reader from(name);
  const std::size_t start = number * units_a_part;
  char16_t unit = 0;
  for (std::size_t at = 0; at < start + units_a_part; ++at) {
    const bool more = from.next(unit);
    if (at >= start)
      part[at - start] = more ? unit : u'\0';
    if (!more)
      break;
  }
  return part;
}
} // namespace detail

} // namespace vtr::fat
