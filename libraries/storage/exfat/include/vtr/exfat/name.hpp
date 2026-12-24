// exFAT names and checksums (Microsoft exFAT File System Specification, 2019): UTF-8 and
// UTF-16 conversions for the API's UTF-8 names, name validity (7.7.3), the name hash over
// the up-cased name (7.6.4), the entry-set checksum (6.3.3), the boot-region and up-case
// table checksums (3.4, 7.2.2), and the up-case table itself (7.2.5), held as the sorted
// list of characters it changes, in caller memory.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace vtr::exfat {

inline constexpr std::size_t max_name_units = 255;     // UTF-16 code units in a name
inline constexpr std::size_t max_name_bytes = 255 * 3; // its UTF-8 (BMP: 3 bytes a unit)

// A name as UTF-16 code units.
struct name16 {
  std::array<char16_t, max_name_units> units{};
  std::size_t size = 0;
  [[nodiscard]] std::u16string_view view() const noexcept { return {units.data(), size}; }
};

// UTF-8 to UTF-16; false for malformed UTF-8 (overlong, surrogates, past U+10FFFF,
// truncated) or more than max_name_units units.
constexpr bool to_utf16(std::string_view s, name16& out) noexcept {
  out.size = 0;
  for (std::size_t i = 0; i < s.size();) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    std::uint32_t cp = 0;
    std::size_t n = 0;
    if (b0 < 0x80) {
      cp = b0;
      n = 1;
    } else if ((b0 & 0xe0) == 0xc0) {
      cp = b0 & 0x1f;
      n = 2;
    } else if ((b0 & 0xf0) == 0xe0) {
      cp = b0 & 0x0f;
      n = 3;
    } else if ((b0 & 0xf8) == 0xf0) {
      cp = b0 & 0x07;
      n = 4;
    } else {
      return false;
    }
    if (i + n > s.size())
      return false;
    for (std::size_t k = 1; k < n; ++k) {
      const auto b = static_cast<unsigned char>(s[i + k]);
      if ((b & 0xc0) != 0x80)
        return false;
      cp = (cp << 6) | (b & 0x3f);
    }
    constexpr std::uint32_t min_for[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < min_for[n] || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
      return false;
    if (cp >= 0x10000) {
      if (out.size + 2 > max_name_units)
        return false;
      cp -= 0x10000;
      out.units[out.size++] = static_cast<char16_t>(0xd800 + (cp >> 10));
      out.units[out.size++] = static_cast<char16_t>(0xdc00 + (cp & 0x3ff));
    } else {
      if (out.size + 1 > max_name_units)
        return false;
      out.units[out.size++] = static_cast<char16_t>(cp);
    }
    i += n;
  }
  return true;
}

// UTF-16 to UTF-8 into `out`; the bytes written. An unpaired surrogate becomes U+FFFD.
constexpr std::size_t to_utf8(std::u16string_view s, std::span<char> out) noexcept {
  std::size_t o = 0;
  const auto put = [&](std::uint32_t b) {
    if (o < out.size())
      out[o++] = static_cast<char>(b);
  };
  for (std::size_t i = 0; i < s.size(); ++i) {
    std::uint32_t cp = s[i];
    if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < s.size() && s[i + 1] >= 0xdc00 &&
        s[i + 1] <= 0xdfff) {
      cp = 0x10000 + ((cp - 0xd800) << 10) + (s[i + 1] - 0xdc00);
      ++i;
    } else if (cp >= 0xd800 && cp <= 0xdfff) {
      cp = 0xfffd;
    }
    const std::size_t need = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (o + need > out.size())
      break;
    if (need == 1) {
      put(cp);
    } else if (need == 2) {
      put(0xc0 | (cp >> 6));
      put(0x80 | (cp & 0x3f));
    } else if (need == 3) {
      put(0xe0 | (cp >> 12));
      put(0x80 | ((cp >> 6) & 0x3f));
      put(0x80 | (cp & 0x3f));
    } else {
      put(0xf0 | (cp >> 18));
      put(0x80 | ((cp >> 12) & 0x3f));
      put(0x80 | ((cp >> 6) & 0x3f));
      put(0x80 | (cp & 0x3f));
    }
  }
  return o;
}

// A character a file name may hold (7.7.3: not 0x00 to 0x1F, " * / : < > ? \ |).
constexpr bool name_char(char16_t c) noexcept {
  if (c < 0x20)
    return false;
  for (char16_t bad : u"\"*/:<>?\\|")
    if (bad != 0 && c == bad)
      return false;
  return true;
}
// 1 to 255 valid characters, not "." or "..".
constexpr bool valid_name(std::u16string_view n) noexcept {
  if (n.empty() || n.size() > max_name_units || n == u"." || n == u"..")
    return false;
  for (char16_t c : n)
    if (!name_char(c))
      return false;
  return true;
}

// The rotate-right-and-add sums the specification uses (3.4.2, 6.3.3, 7.6.4).
constexpr std::uint32_t sum32(std::uint32_t s, std::uint8_t b) noexcept {
  return ((s & 1) ? 0x80000000u : 0u) + (s >> 1) + b;
}
constexpr std::uint16_t sum16(std::uint16_t s, std::uint8_t b) noexcept {
  return static_cast<std::uint16_t>(((s & 1) ? 0x8000u : 0u) + (s >> 1) + b);
}

// The boot checksum over one sector of the main or backup boot region's first eleven;
// `index` 0 skips VolumeFlags (106, 107) and PercentInUse (112), which change without the
// checksum changing.
constexpr std::uint32_t boot_checksum(std::uint32_t s, std::span<const std::byte> sector,
                                      std::uint32_t index) noexcept {
  for (std::size_t i = 0; i < sector.size(); ++i) {
    if (index == 0 && (i == 106 || i == 107 || i == 112))
      continue;
    s = sum32(s, std::to_integer<std::uint8_t>(sector[i]));
  }
  return s;
}
// The up-case table's checksum over its bytes (7.2.2), carried across sectors.
constexpr std::uint32_t table_checksum(std::uint32_t s, std::span<const std::byte> b) noexcept {
  for (std::byte x : b)
    s = sum32(s, std::to_integer<std::uint8_t>(x));
  return s;
}
// SetChecksum (6.3.3) over a whole entry set, skipping the field itself (bytes 2, 3).
constexpr std::uint16_t set_checksum(std::span<const std::byte> set) noexcept {
  std::uint16_t s = 0;
  for (std::size_t i = 0; i < set.size(); ++i) {
    if (i == 2 || i == 3)
      continue;
    s = sum16(s, std::to_integer<std::uint8_t>(set[i]));
  }
  return s;
}
// NameHash (7.6.4) of an up-cased name: each unit's low byte, then its high byte.
constexpr std::uint16_t name_hash(std::u16string_view upcased) noexcept {
  std::uint16_t h = 0;
  for (char16_t c : upcased) {
    h = sum16(h, static_cast<std::uint8_t>(c & 0xff));
    h = sum16(h, static_cast<std::uint8_t>(c >> 8));
  }
  return h;
}

// The up-case table as the characters it changes: entry (from << 16 | to), sorted by
// `from`, in the caller's span. Characters not listed map to themselves.
class upcase_map {
public:
  constexpr upcase_map() noexcept = default;
  constexpr explicit upcase_map(std::span<std::uint32_t> room) noexcept : room_(room) {}
  constexpr void clear() noexcept { count_ = 0; }
  // Adds a mapping (in increasing `from` order); false when there is no room.
  constexpr bool add(char16_t from, char16_t to) noexcept {
    if (from == to)
      return true;
    if (count_ == room_.size())
      return false;
    room_[count_++] = (std::uint32_t{from} << 16) | to;
    return true;
  }
  [[nodiscard]] constexpr char16_t up(char16_t c) const noexcept {
    if (count_ == 0 || c < room_[0] >> 16)
      return c;
    // The first mapping and those of the characters after it are side by side: of ASCII, the
    // letters of the usual table.
    const std::size_t guess = c - (room_[0] >> 16);
    if (guess < count_ && room_[guess] >> 16 == c)
      return static_cast<char16_t>(room_[guess] & 0xffff);
    std::size_t lo = 0, hi = count_;
    while (lo < hi) {
      const std::size_t mid = lo + (hi - lo) / 2;
      const auto from = static_cast<char16_t>(room_[mid] >> 16);
      if (from == c)
        return static_cast<char16_t>(room_[mid] & 0xffff);
      if (from < c)
        lo = mid + 1;
      else
        hi = mid;
    }
    return c;
  }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return count_; }
  [[nodiscard]] constexpr std::size_t capacity() const noexcept { return room_.size(); }

private:
  std::span<std::uint32_t> room_{};
  std::size_t count_ = 0;
};

// Room for the up-case table's mappings: mkfs.exfat's recommended table (exfatprogs 1.2.2,
// 5,836 bytes compressed) changes 874 characters.
inline constexpr std::size_t upcase_room = 2048;

// Decompresses an up-case table (7.2.5: 0xFFFF n skips n identity characters) a sector at
// a time, into an upcase_map, with its checksum.
struct upcase_reader {
  upcase_map* map = nullptr;
  std::uint32_t index = 0, checksum = 0;
  bool after_ffff = false, overflow = false, too_long = false;
  // Feeds `b` (an even number of bytes).
  constexpr void feed(std::span<const std::byte> b) noexcept {
    checksum = table_checksum(checksum, b);
    for (std::size_t i = 0; i + 1 < b.size(); i += 2) {
      const auto v = static_cast<char16_t>(std::to_integer<std::uint16_t>(b[i]) |
                                           (std::to_integer<std::uint16_t>(b[i + 1]) << 8));
      if (after_ffff) {
        index += v;
        after_ffff = false;
      } else if (v == 0xffff) {
        after_ffff = true;
      } else {
        if (index > 0xffff) {
          too_long = true;
          return;
        }
        if (!map->add(static_cast<char16_t>(index), v))
          overflow = true;
        ++index;
      }
    }
  }
};

} // namespace vtr::exfat
