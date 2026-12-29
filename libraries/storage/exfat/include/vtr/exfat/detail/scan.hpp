// The directory scans of exfat's volume: read_system_entries (the root's bitmap, up-case and label
// entries at mount, an unknown critical primary refused), finish_set (an entry set checked and
// decoded), hash_of and name_of (the name in a set's bytes), may_be_wanted (a lookup's early look
// at a set's entries) and scan_step (the next valid file entry set, with broken sets, secondary
// entries outside a set and a subdirectory's critical primaries classified for the checker and
// repair; exFAT 6.3, 6.4, 7.1 to 7.7, 8.2). Their declarations and contracts are in volume
// (`../exfat.hpp`), which includes this file at its end; it is not included on its own.
#pragma once

namespace vtr::exfat {

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::read_system_entries() {
  bm_ = {};
  upf_ = {};
  std::uint32_t up_sum = 0;
  bool have_bm = false, have_up = false, passed_over = false;
  dir_cursor c = list(root_);
  for (;;) {
    const std::uint64_t at = c.index;
    slot_pos p;
    std::uint64_t m = 0;
    const step st = dir_step(c, p, m);
    if (st == step::corrupt)
      co_return std::unexpected(error::corrupt);
    if (st != step::ok && st != step::miss)
      break;
    const bool of_fat = st == step::miss;
    const std::byte* s = of_fat ? nullptr : fast(p.lba, kind::dir, access::read);
    if (s == nullptr) {
      c.index = at;
      const auto loaded =
          co_await load_or_pass(c, of_fat ? m : p.lba, of_fat ? kind::alloc : kind::dir);
      if (!loaded)
        co_return std::unexpected(loaded.error());
      passed_over = passed_over || !*loaded;
      continue;
    }
    const std::byte* d = s + p.offset;
    const auto type = std::to_integer<std::uint8_t>(d[0]);
    if (type == entry_type::end)
      break;
    if (entry_type::unknown_critical(type)) // 8.2: the volume is invalid; repair cannot know
      co_return std::unexpected(error::unsupported); // what such an entry holds
    if (type == entry_type::bitmap && !have_bm) {
      // With two FATs, the bitmap whose flag names the active one.
      if ((std::to_integer<std::uint8_t>(d[1]) & 1) != (l_.num_fats == 2 ? l_.active_fat : 0))
        continue;
      bm_.first_cluster = load_le32(d + 20);
      bm_.size = bm_.valid = load_le64(d + 24);
      have_bm = true;
    } else if (type == entry_type::upcase && !have_up) {
      up_sum = load_le32(d + 4);
      upf_.first_cluster = load_le32(d + 20);
      upf_.size = upf_.valid = load_le64(d + 24);
      have_up = true;
    } else if (type == entry_type::label && label_size_ == 0) {
      const std::uint8_t n = std::to_integer<std::uint8_t>(d[1]);
      if (n <= 11) {
        std::array<char16_t, 11> u{};
        for (std::uint8_t i = 0; i < n; ++i)
          u[i] = static_cast<char16_t>(load_le16(d + 2 + 2 * i));
        label_size_ = to_utf8({u.data(), n}, label_);
      }
    }
  }
  if (passed_over && (!have_bm || !have_up)) { // files are read without either
    bm_ = upf_ = {};
    up_sum_ = 1; // not the empty table's: load_upcase() fails
    co_return result<void>{};
  }
  if (!have_bm || !have_up)
    co_return std::unexpected(error::corrupt);
  if (!l_.valid_cluster(bm_.first_cluster) ||
      bm_.size < (std::uint64_t{l_.cluster_count} + 7) / 8 ||
      clusters_for(bm_.size) > l_.cluster_count)
    co_return std::unexpected(error::corrupt);
  if (!l_.valid_cluster(upf_.first_cluster) || upf_.size == 0 || upf_.size > 2 * 65536 ||
      (upf_.size & 1))
    co_return std::unexpected(error::corrupt);
  for (file* f : {&bm_, &upf_}) {
    f->system = true;
    f->clusters = static_cast<std::uint32_t>(clusters_for(f->size));
    // A chain whose clusters are consecutive is used as such (the common layout).
    auto contiguous = co_await chain_is_run(f->first_cluster, f->clusters);
    // To save files the table of letters is tried as one, since its checksum tells; of the bitmap,
    // which has none, only the first cluster is known then.
    if (!contiguous && contiguous.error() == error::io && pass_over_ != nullptr)
      contiguous = f == &upf_;
    if (!contiguous)
      co_return std::unexpected(contiguous.error());
    f->contiguous = *contiguous;
  }
  up_sum_ = up_sum;
  co_return result<void>{};
}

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
  for (std::size_t k = 0; k < names; ++k)
    if (std::to_integer<std::uint8_t>(raw[32 * (2 + k)]) != entry_type::name)
      return false;
  entry_record& e = s.e;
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
  e.hash_ok = hash_of(s.buf) == load_le16(raw + 32 + 4);
  e.slot_count = s.total;
  return true;
}

template <io::block_device D, std::size_t CacheSectors>
std::uint16_t volume<D, CacheSectors>::hash_of(const set_bytes& set) const noexcept {
  std::uint16_t hash = 0;
  for (std::size_t i = 0; i < std::to_integer<std::size_t>(set[32 + 3]); ++i)
    hash = name_hash(hash, up_.up(static_cast<char16_t>(load_le16(&set[unit_place(i)]))));
  return hash;
}

template <io::block_device D, std::size_t CacheSectors>
std::size_t volume<D, CacheSectors>::name_of(const set_bytes& set, std::span<char> out) noexcept {
  name16 units;
  units.size = std::to_integer<std::size_t>(set[32 + 3]);
  for (std::size_t i = 0; i < units.size; ++i)
    units.units[i] = static_cast<char16_t>(load_le16(&set[unit_place(i)]));
  return to_utf8(units.view(), out);
}

// The stored NameHash is not used, though 7.6.4 calls a different one a sure mismatch: a set
// whose hash is wrong is damage that check() reports, and its file is still found.
template <io::block_device D, std::size_t CacheSectors>
bool volume<D, CacheSectors>::may_be_wanted(scan_state& s) const noexcept {
  const std::byte* entry = s.buf.data() + 32 * (s.count - 1);
  const auto type = std::to_integer<std::uint8_t>(entry[0]);
  if (s.count == 2) {
    s.spelled = utf16_reader(s.wanted);
    return type == entry_type::stream && std::to_integer<std::uint8_t>(entry[3]) == s.wanted_units;
  }
  char16_t unit = 0; // none is left for an entry after the name's
  for (std::size_t i = 0; i < units_an_entry && s.spelled.next(unit); ++i)
    if (up_.up(static_cast<char16_t>(load_le16(entry + 2 + 2 * i))) != up_.up(unit))
      return false;
  return true; // its type is for finish_set() to check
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
      if (type != entry_type::file) {
        if (s.in_root || !entry_type::critical_primary(type))
          continue;    // the root's system entries, or a benign primary (kept, 8.2)
        ++s.misplaced; // 8.2: it makes this directory invalid
        if (!s.stop_on_broken)
          continue;
        // Repair deletes it; its secondaries are then orphans.
        s.e.slots.put(0, pos, l_.sector_shift);
        s.broken_n = 1;
        return step::broken;
      }
      const std::uint8_t sc = std::to_integer<std::uint8_t>(entry[1]);
      if (sc < 2 || sc + 1 > static_cast<int>(max_set_entries)) {
        s.e.slots.put(0, pos, l_.sector_shift);
        s.count = 1;
        if (drop())
          return step::broken;
        continue;
      }
      s.total = static_cast<std::uint8_t>(sc + 1);
      std::memcpy(s.buf.data(), entry, 32);
      s.e.slots.put(0, pos, l_.sector_shift);
      s.count = 1;
      continue;
    }
    if (s.count == 0) {
      if (s.orphan() && s.stop_on_broken) { // a secondary of no set
        s.e.slots.put(0, pos, l_.sector_shift);
        s.broken_n = 1;
        return step::broken;
      }
      continue;
    }
    std::memcpy(s.buf.data() + 32 * s.count, entry, 32);
    s.e.slots.put(s.count++, pos, l_.sector_shift);
    if (!s.wanted.empty() && !may_be_wanted(s)) {
      s.count = 0; // its other entries are passed over as secondaries of no set
      continue;
    }
    if (s.count < s.total)
      continue;
    const std::uint8_t n = s.count;
    s.count = 0;
    if (finish_set(s))
      return step::ok;
    s.wanted_broken = !s.wanted.empty();
    s.count = n;
    if (drop())
      return step::broken;
  }
}

} // namespace vtr::exfat
