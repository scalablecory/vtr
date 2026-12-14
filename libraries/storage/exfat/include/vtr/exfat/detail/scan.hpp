// The directory scan of exfat's volume: finish_set (an entry set checked and decoded) and
// scan_step (the next valid file entry set, with broken sets and secondary entries outside
// a set classified for the checker and repair; exFAT 6.3, 6.4, 7.4 to 7.7, 8.2). Their
// declarations and contracts are in volume (`../exfat.hpp`), which includes this file at
// its end; it is not included on its own.
#pragma once

namespace vtr::exfat {

template <io::block_device D, std::size_t CacheSectors>
bool volume<D, CacheSectors>::finish_set(scan_state& s) const noexcept {
  const std::byte* raw = s.buf.data();
  if (std::to_integer<std::uint8_t>(raw[32]) != entry_type::stream)
    return false;
  if (set_checksum({raw, std::size_t{s.total} * 32}) != load_le16(raw + 2))
    return false;
  const std::uint8_t len = std::to_integer<std::uint8_t>(raw[32 + 3]);
  const std::size_t names = (std::size_t{len} + 14) / 15;
  if (len == 0 || 2 + names > s.total)
    return false;
  s.units.size = len;
  for (std::size_t k = 0; k < names; ++k) {
    const std::byte* n = raw + 32 * (2 + k);
    if (std::to_integer<std::uint8_t>(n[0]) != entry_type::name)
      return false;
    for (std::size_t i = 0; i < 15 && k * 15 + i < len; ++i)
      s.units.units[k * 15 + i] = static_cast<char16_t>(load_le16(n + 2 + 2 * i));
  }
  entry_info& e = s.e;
  e.attributes = load_le16(raw + 4);
  e.create_time = load_le32(raw + 8);
  e.modify_time = load_le32(raw + 12);
  const std::uint8_t flags = std::to_integer<std::uint8_t>(raw[32 + 1]);
  e.contiguous = (flags & 2) != 0;
  e.valid = load_le64(raw + 32 + 8);
  e.first_cluster = load_le32(raw + 32 + 20);
  e.size = load_le64(raw + 32 + 24);
  if (e.first_cluster == 0) // no allocation: nothing to read
    e.size = e.valid = 0;
  std::uint16_t h = 0;
  for (std::size_t i = 0; i < len; ++i) {
    const char16_t u = up_.up(s.units.units[i]);
    h = sum16(h, static_cast<std::uint8_t>(u & 0xff));
    h = sum16(h, static_cast<std::uint8_t>(u >> 8));
  }
  e.hash_ok = h == load_le16(raw + 32 + 4);
  e.name_size = to_utf8(s.units.view(), e.name);
  e.slot_count = s.total;
  return true;
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::scan_step(dir_cursor& c, scan_state& s, std::uint64_t& miss,
                                        kind& mk) noexcept -> step {
  // A set that cannot be completed: counted, and for repair reported with its entries.
  const auto drop = [&s]() noexcept {
    ++s.bad_sets;
    s.broken_n = s.count;
    s.count = 0;
    return s.stop_on_broken;
  };
  for (;;) {
    const std::uint64_t at = c.index;
    slot_pos pos;
    const step st = dir_step(c, pos, miss);
    if (st == step::miss) {
      mk = kind::alloc;
      return st;
    }
    if (st == step::eoc) {
      c.done = true;
      if (s.count != 0 && drop())
        return step::broken; // the next call ends: the cursor is done
      return step::end;
    }
    if (st != step::ok)
      return st;
    const std::byte* sec = fast(pos.lba, kind::dir, access::read);
    if (sec == nullptr) {
      c.index = at;
      miss = pos.lba;
      mk = kind::dir;
      return step::miss;
    }
    const std::byte* entry = sec + pos.offset;
    const auto type = std::to_integer<std::uint8_t>(entry[0]);
    if (type == entry_type::end) {
      c.done = true;
      if (s.count != 0 && drop())
        return step::broken;
      return step::end;
    }
    if (!(type & entry_type::in_use)) {
      s.benign_left = 0;
      if (s.count != 0 && drop())
        return step::broken;
      continue;
    }
    if (!(type & entry_type::secondary)) { // a primary entry
      if (s.count != 0 && drop()) {
        c.index = at; // read this primary again on the next call
        return step::broken;
      }
      s.count = 0; // a critical primary but a file (bitmap, up-case, label) has no secondaries
      s.benign_left = type & entry_type::benign ? std::to_integer<std::uint8_t>(entry[1]) : 0;
      if (type != entry_type::file)
        continue;
      const std::uint8_t sc = std::to_integer<std::uint8_t>(entry[1]);
      if (sc < 2 || sc + 1 > static_cast<int>(max_set_entries)) {
        s.e.slots[0] = pos;
        s.count = 1;
        if (drop())
          return step::broken;
        continue;
      }
      s.total = static_cast<std::uint8_t>(sc + 1);
      std::memcpy(s.buf.data(), entry, 32);
      s.e.slots[0] = pos;
      s.count = 1;
      continue;
    }
    if (s.count == 0) {
      if (s.orphan() && s.stop_on_broken) { // a secondary of no set
        s.e.slots[0] = pos;
        s.broken_n = 1;
        return step::broken;
      }
      continue;
    }
    std::memcpy(s.buf.data() + 32 * s.count, entry, 32);
    s.e.slots[s.count++] = pos;
    if (s.count < s.total)
      continue;
    const std::uint8_t n = s.count;
    s.count = 0;
    if (finish_set(s))
      return step::ok;
    s.count = n;
    if (drop())
      return step::broken;
  }
}

} // namespace vtr::exfat
