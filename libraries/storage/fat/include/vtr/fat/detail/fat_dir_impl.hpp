// The bodies of fat::volume's writes (write_bytes, undo_extend), directory entries (write_short,
// to_file, update_entry, hide_new_sizes, show_new_sizes, dir_step, scan_step, search, dir_is_empty,
// walk_to_parent, set_claims, create_entry) and FSInfo. Their declarations and contracts are in
// `../fat.hpp`, which includes this file at its end; included first, it includes fat.hpp, which
// then finishes this file's definitions.
#pragma once

#include <vtr/fat/fat.hpp> // IWYU pragma: keep

namespace vtr::fat {

template <io::block_device D, std::size_t CacheSectors>
task<result<std::size_t>> volume<D, CacheSectors>::write_bytes(file& f, std::uint64_t offset,
                                                               std::span<std::byte> data,
                                                               bool zeros_only) {
  if (!f.writable)
    co_return std::unexpected(error::read_only);
  if (auto w = may_write(); !w)
    co_return std::unexpected(w.error());
  if (f.is_dir())
    co_return std::unexpected(error::is_dir);
  // Checked before the sum, which would wrap for an offset near 2^64.
  if (offset > 0xffffffffu || data.size() > 0xffffffffu - offset)
    co_return std::unexpected(error::too_large);
  const std::uint64_t end = zeros_only ? offset : offset + data.size();
  if (data.empty() && (!zeros_only || end == f.size))
    co_return std::size_t{0}; // an empty write changes nothing
  // Every cluster first: with no space, undo and change nothing.
  const std::uint32_t need =
      static_cast<std::uint32_t>((end + l_.cluster_bytes - 1) / l_.cluster_bytes);
  auto have = co_await chain_reach(f, need);
  if (!have)
    co_return std::unexpected(have.error());
  if (need > *have) {
    const std::uint32_t old_first = f.first_cluster;
    // The extension walks the handle's position to the new end; the data's first
    // cluster lies before it, so the position before is kept for the data to walk from.
    const std::uint32_t at_index = f.cached_index, at_cluster = f.cached_cluster;
    auto c = co_await cluster_at(f, need - 1, true);
    if (!c) {
      if (c.error() == error::no_space) // give back what this call took
        (void)co_await undo_extend(f, old_first, *have);
      co_return std::unexpected(c.error());
    }
    f.cached_index = at_index;
    f.cached_cluster = at_cluster;
  }
  // Zero the gap between the old end and the write, then the data, a sector or a run at a time.
  const std::uint64_t gap_end = zeros_only ? end : offset;
  std::uint64_t pos = f.size < gap_end ? f.size : gap_end;
  std::size_t done = 0;
  while (pos < gap_end || done < data.size()) {
    const bool gap = pos < gap_end;
    if (!gap)
      pos = offset + done;
    std::uint32_t c = 0;
    for (;;) {
      std::uint64_t m = 0;
      const step st =
          cluster_step(f, static_cast<std::uint32_t>(pos / l_.cluster_bytes), false, c, m);
      if (st == step::ok)
        break;
      if (st != step::miss)
        co_return std::unexpected(error::corrupt);
      if (auto r = co_await load(m, kind::fat); !r)
        co_return std::unexpected(r.error());
    }
    const std::uint32_t in_cluster = static_cast<std::uint32_t>(pos % l_.cluster_bytes);
    const std::uint64_t lba = l_.cluster_sector(c) + in_cluster / ss_;
    const std::uint32_t in_sector = in_cluster % ss_;
    const auto rest = data.subspan(done);
    if (const std::uint32_t run = gap ? 0 : run_at(f, pos, lba, rest, block::direction::write)) {
      const auto bytes = rest.first(std::size_t{run} * ss_);
      flush_.written(); // before a FAT or directory sector that names these
      stats_.sector_writes += run;
      const bool written =
          co_await block::transfer(*dev_, block::direction::write, lba, run, bytes);
      block::run_written(std::span<cache_entry>(cache_), lba, run, written);
      if (!written)
        co_return std::unexpected(error::io);
      flush_.left_cache();
      done += bytes.size();
      continue;
    }
    std::uint64_t n = ss_ - in_sector;
    const std::uint64_t left = gap ? gap_end - pos : rest.size();
    if (n > left)
      n = left;
    // A whole sector written, or one past the old end of the file: nothing to keep.
    const bool whole = in_sector == 0 && n == ss_;
    const bool beyond = pos - in_sector >= f.size;
    const access a = whole || beyond ? access::overwrite : access::write;
    std::byte* s = fast(lba, kind::data, a);
    if (s == nullptr) {
      auto r = co_await sector(lba, kind::data, a);
      if (!r)
        co_return std::unexpected(r.error());
      s = *r;
    }
    if (gap) {
      std::memset(s + in_sector, 0, static_cast<std::size_t>(n));
      pos += n;
    } else {
      std::memcpy(s + in_sector, rest.data(), static_cast<std::size_t>(n));
      done += static_cast<std::size_t>(n);
    }
  }
  if (end > f.size)
    f.size = static_cast<std::uint32_t>(end);
  f.attributes |= attr::archive;
  if (auto r = co_await update_entry(f); !r)
    co_return std::unexpected(r.error());
  co_return done;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::undo_extend(file& f, std::uint32_t old_first,
                                                        std::uint32_t had) {
  f.cached_index = f.cached_cluster = 0;
  if (had == 0) {
    const std::uint32_t first = f.first_cluster;
    f.first_cluster = old_first;
    if (first != 0)
      co_return co_await free_chain(first);
    co_return result<void>{};
  }
  auto last = co_await cluster_at(f, had - 1);
  if (!last)
    co_return std::unexpected(last.error());
  auto n = co_await fat_get(*last);
  if (!n)
    co_return std::unexpected(n.error());
  if (auto r = co_await fat_put(*last, l_.eoc()); !r)
    co_return r;
  if (!l_.is_eoc(*n) && *n != 0)
    co_return co_await free_chain(*n);
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
void volume<D, CacheSectors>::write_short(std::byte* p, const short_name& n,
                                          std::uint8_t attributes, std::uint32_t cluster,
                                          std::uint32_t size) const noexcept {
  std::memset(p, 0, 32);
  for (int i = 0; i < 11; ++i)
    p[i] = std::byte{n[i]};
  p[11] = std::byte{attributes};
  store_le16(p + 14, time_);
  store_le16(p + 16, date_);
  store_le16(p + 18, date_);
  store_le16(p + 20, static_cast<std::uint16_t>(cluster >> 16));
  store_le16(p + 22, time_);
  store_le16(p + 24, date_);
  store_le16(p + 26, static_cast<std::uint16_t>(cluster));
  store_le32(p + 28, size);
}

template <io::block_device D, std::size_t CacheSectors>
file volume<D, CacheSectors>::to_file(const entry_info& e) const noexcept {
  file f;
  f.first_cluster = e.first_cluster;
  f.size = e.is_dir() ? 0 : e.size;
  f.attributes = e.attributes;
  f.entry = e.where();
  f.mount = mount_number_;
  return f;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::update_entry(const file& f) {
  if (f.root)
    co_return result<void>{};
  if (new_count_ == new_.size()) // first of all: a sync may take the entry's cache slot
    if (auto r = co_await sync(); !r)
      co_return r;
  std::byte* s = fast(f.entry.lba, kind::dir, access::write);
  if (s == nullptr) {
    auto r = co_await sector(f.entry.lba, kind::dir, access::write);
    if (!r)
      co_return std::unexpected(r.error());
    s = *r;
  }
  std::byte* p = s + f.entry.offset;
  if (f.first_cluster != 0 && f.first_cluster != first_cluster(p))
    new_[new_count_++] = {static_cast<std::uint32_t>(f.entry.lba), f.entry.offset};
  p[11] = std::byte{f.attributes};
  store_le16(p + 20, static_cast<std::uint16_t>(f.first_cluster >> 16));
  store_le16(p + 22, time_);
  store_le16(p + 24, date_);
  store_le16(p + 26, static_cast<std::uint16_t>(f.first_cluster));
  store_le32(p + 28, f.is_dir() ? 0 : f.size);
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
bool volume<D, CacheSectors>::hide_new_sizes() noexcept {
  bool any = false;
  for (new_file& f : std::span(new_).first(new_count_)) {
    f.size = 0;
    for (std::size_t i = 0; i < CacheSectors; ++i) {
      const cache_entry& e = cache_[i];
      // A clean one was in a directory's new cluster, written with the data.
      if (!e.valid || !e.dirty || e.lba != f.lba)
        continue;
      std::byte* size = memory(i) + f.offset + 28;
      f.size = load_le32(size);
      store_le32(size, 0);
      any |= f.size != 0;
    }
  }
  return any;
}

template <io::block_device D, std::size_t CacheSectors>
void volume<D, CacheSectors>::show_new_sizes() noexcept {
  for (const new_file& f : std::span(new_).first(new_count_))
    if (f.size != 0) // its sector is still cached: writing sectors back takes no slot
      store_le32(fast(f.lba, kind::dir, access::write) + f.offset + 28, f.size);
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::dir_step(dir_cursor& c, slot_pos& p, std::uint64_t& miss) noexcept
    -> step {
  if (c.done)
    return step::end;
  if (c.fixed_root) {
    if (c.index >= l_.root_entries) {
      c.done = true;
      return step::end;
    }
    const std::uint32_t per_sector = ss_ / 32;
    p = {l_.root_start + c.index / per_sector,
         static_cast<std::uint32_t>(c.index % per_sector) * 32};
    ++c.index;
    return step::ok;
  }
  const std::uint32_t per_cluster = l_.cluster_bytes / 32;
  if (c.index != 0 && c.index % per_cluster == 0) { // on to the next cluster
    if (c.index / per_cluster > l_.cluster_count)
      return step::corrupt; // longer than the volume: a loop
    std::uint32_t n = 0;
    if (!fat_peek(c.cluster, n, miss))
      return step::miss;
    if (l_.is_eoc(n))
      return step::eoc;
    if (!l_.valid_cluster(n))
      return step::corrupt;
    c.cluster = n;
  }
  if (!l_.valid_cluster(c.cluster))
    return step::corrupt;
  p = slot_at(c);
  return step::ok;
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::scan_step(dir_cursor& c, scan_state& s, std::uint64_t& miss,
                                        kind& mk) noexcept -> step {
  for (;;) {
    const dir_cursor before = c;
    slot_pos p;
    const step st = dir_step(c, p, miss);
    if (st == step::miss) {
      mk = kind::fat;
      return st;
    }
    if (st == step::eoc) {
      c.done = true;
      return step::end;
    }
    if (st != step::ok)
      return st;
    if (before.index >= max_dir_entries)
      return step::corrupt; // a chain that is a loop would be read as often as the volume is long
    const std::byte* sec = fast(p.lba, kind::dir, access::read);
    if (sec == nullptr) {
      c = before;
      miss = p.lba;
      mk = kind::dir;
      return step::miss;
    }
    const std::byte* d = sec + p.offset;
    const auto first = std::to_integer<std::uint8_t>(d[0]);
    const auto a = std::to_integer<std::uint8_t>(d[11]);
    if (first == 0x00) { // the end of the directory
      c.done = true;
      return step::end;
    }
    if (first == 0xe5) {
      s.lfn_ok = false;
      s.lfn_slots = 0;
      continue;
    }
    if ((a & 0x3f) == attr::long_name) {
      const std::uint8_t seq = first & 0x3f;
      if (first & 0x40) { // the last part of a name, which comes first
        if (seq == 0 || seq > 20) {
          s.lfn_ok = false;
          s.lfn_slots = 0;
          continue;
        }
        s.lfn_ok = true;
        s.expect = seq;
        s.checksum = std::to_integer<std::uint8_t>(d[13]);
        s.lfn_len = 13u * seq;
        s.lfn.fill(0xffff);
        s.lfn_slots = 0;
      } else if (!s.lfn_ok || seq != s.expect ||
                 std::to_integer<std::uint8_t>(d[13]) != s.checksum) {
        s.lfn_ok = false;
        s.lfn_slots = 0;
        continue;
      }
      if (s.lfn_slots < 20)
        s.e.slots[s.lfn_slots++] = p;
      const std::size_t base = 13u * (seq - 1);
      constexpr int at[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
      for (int k = 0; k < 13; ++k)
        s.lfn[base + k] = static_cast<char16_t>(load_le16(d + at[k]));
      s.expect = static_cast<std::uint8_t>(seq - 1);
      continue;
    }
    if (a & attr::volume_id) { // a label, not a file
      s.lfn_ok = false;
      s.lfn_slots = 0;
      continue;
    }
    entry_info& e = s.e;
    for (int k = 0; k < 11; ++k)
      e.sname[k] = std::to_integer<std::uint8_t>(d[k]);
    e.attributes = a;
    e.nt_flags = std::to_integer<std::uint8_t>(d[12]);
    e.first_cluster = (std::uint32_t{load_le16(d + 20)} << 16) | load_le16(d + 26);
    if (l_.type != fat_type::fat32)
      e.first_cluster &= 0xffff;
    e.size = load_le32(d + 28);
    e.write_time = load_le16(d + 22);
    e.write_date = load_le16(d + 24);
    e.name_size = 0;
    if (s.lfn_ok && s.expect == 0 && short_name_checksum(e.sname) == s.checksum) {
      std::size_t used = 0;
      while (used < s.lfn_len && s.lfn[used] != 0 && s.lfn[used] != 0xffff)
        ++used;
      e.name_size = to_utf8({s.lfn.data(), used}, e.name);
    }
    if (e.name_size != 0) {
      e.has_long_name = true;
      e.slot_count = s.lfn_slots;
    } else {
      e.has_long_name = false;
      e.name_size = short_name_text(e.sname, e.nt_flags, e.name);
      e.slot_count = 0;
    }
    e.slots[e.slot_count++] = p;
    s.lfn_ok = false;
    s.lfn_slots = 0;
    return step::ok;
  }
}

template <io::block_device D, std::size_t CacheSectors>
task<result<entry_info>> volume<D, CacheSectors>::search(const file& dir, const name16* name,
                                                         const short_name* sn) {
  if (!dir.is_dir())
    co_return std::unexpected(error::not_dir);
  dir_cursor c = list(dir);
  scan_state s;
  for (;;) {
    std::uint64_t m = 0;
    kind mk = kind::dir;
    const step st = scan_step(c, s, m, mk);
    if (st == step::miss) {
      if (auto r = co_await load(m, mk); !r)
        co_return std::unexpected(r.error());
      continue;
    }
    if (st == step::corrupt)
      co_return std::unexpected(error::corrupt);
    if (st != step::ok)
      co_return std::unexpected(error::not_found);
    if (sn != nullptr && s.e.sname == *sn)
      co_return s.e;
    if (name != nullptr && !is_dot(s.e.sname)) {
      name16 have;
      if (s.e.has_long_name && to_utf16(s.e.name_view(), have) &&
          same_name(have.view(), name->view()))
        co_return s.e;
      char text[13];
      const std::size_t n = short_name_text(s.e.sname, 0, text);
      if (to_utf16({text, n}, have) && same_name(have.view(), name->view()))
        co_return s.e;
    }
    s.reset();
  }
}

template <io::block_device D, std::size_t CacheSectors>
task<result<bool>> volume<D, CacheSectors>::dir_is_empty(const file& dir) {
  dir_cursor c = list(dir);
  auto e = co_await next(c);
  if (e)
    co_return false;
  if (e.error() == error::not_found)
    co_return true;
  co_return std::unexpected(e.error());
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::walk_to_parent(std::string_view path, file& dir,
                                                           std::string_view& leaf) {
  dir = root();
  leaf = {};
  std::size_t i = 0;
  for (;;) {
    while (i < path.size() && path[i] == '/')
      ++i;
    if (i == path.size())
      co_return result<void>{};
    std::size_t j = path.find('/', i);
    if (j == std::string_view::npos)
      j = path.size();
    const std::string_view part = path.substr(i, j - i);
    std::size_t k = j;
    while (k < path.size() && path[k] == '/')
      ++k;
    if (k == path.size()) {
      leaf = part;
      co_return result<void>{};
    }
    auto e = co_await find(dir, part);
    if (!e)
      co_return std::unexpected(e.error());
    if (!e->is_dir())
      co_return std::unexpected(error::not_dir);
    dir = to_file(*e);
    i = k;
  }
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::set_claims(std::span<const slot_pos> slots,
                                                       std::uint32_t cluster, slot_pos end,
                                                       bool whole) {
  for (std::size_t i = 0; i < slots.size() + (end.lba != 0); ++i) {
    const slot_pos at = i < slots.size() ? slots[i] : end;
    const std::uint32_t want = i + 1 == slots.size() ? cluster : 0;
    std::byte* s = fast(at.lba, kind::dir, access::read);
    if (s == nullptr) {
      auto r = co_await sector(at.lba, kind::dir, access::read);
      if (!r)
        co_return std::unexpected(r.error());
      s = *r;
    }
    std::byte* p = s + at.offset;
    // A slot that is neither deleted nor empty stood behind the directory's end.
    const bool behind = i == slots.size() || (p[0] != std::byte{0} && p[0] != std::byte{0xe5});
    const bool name_part = whole && i + 1 < slots.size();
    // The disk may still have a deleted name's part here that counts: remove() leaves those for
    // the next sync. A torn write of the short entry over it would be a file.
    if (whole && i + 1 == slots.size() && p[0] == std::byte{0xe5} &&
        p[11] == std::byte{attr::long_name})
      claims_set_ = true;
    if (!behind && first_cluster(p) == want && (!name_part || p[11] == std::byte{attr::long_name}))
      continue;
    (void)fast(at.lba, kind::dir, access::write); // marks it dirty: it is there
    if (behind)
      p[0] = std::byte{0};
    if (name_part)
      p[11] = std::byte{attr::long_name};
    store_le16(p + 20, static_cast<std::uint16_t>(want >> 16));
    store_le16(p + 26, static_cast<std::uint16_t>(want));
    store_le32(p + 28, 0);
    claims_set_ = true;
  }
  // Also after an earlier sync that failed: the cache shows the slots set, the device may not.
  if (claims_set_)
    if (auto r = co_await sync(); !r)
      co_return r;
  claims_set_ = false;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<entry_info>>
volume<D, CacheSectors>::create_entry(const file& dir, std::string_view name,
                                      std::uint8_t attributes, std::uint32_t cluster, bool whole) {
  name16 n;
  if (!to_utf16(name, n) || !valid_name(n.view()))
    co_return std::unexpected(error::invalid_name);
  short_name sn;
  const bool exact = exact_short_name(n.view(), sn);
  std::uint32_t lfn_slots = 0;
  if (!exact) {
    lfn_slots = static_cast<std::uint32_t>((n.size + 12) / 13);
    bool lossy = false;
    const short_name basis = basis_name(n.view(), lossy);
    // The first ~k not taken (6.2: a numeric tail always, since the long name is kept).
    bool found = false;
    for (std::uint32_t k = 1; k < 1000000 && !found; ++k) {
      sn = with_tail(basis, k);
      auto taken = co_await search(dir, nullptr, &sn);
      if (!taken && taken.error() != error::not_found)
        co_return std::unexpected(taken.error());
      found = !taken;
    }
    if (!found)
      co_return std::unexpected(error::no_space);
  }
  const std::uint32_t total = lfn_slots + 1;
  // A run of `total` free slots, growing the directory if needed.
  entry_info e;
  dir_cursor c = list(dir);
  std::uint32_t run = 0;
  slot_pos end;       // the slot after them when it becomes the directory's end and is not empty
  bool ended = false; // the end mark was met: what stands behind it is no entry
  for (;;) {
    slot_pos at;
    std::uint64_t m = 0;
    const step st = dir_step(c, at, m);
    if (st == step::miss) {
      if (auto r = co_await load(m, kind::fat); !r)
        co_return std::unexpected(r.error());
      continue;
    }
    if (run == total && st != step::ok)
      break; // the directory's last slot is taken
    if (st == step::corrupt)
      co_return std::unexpected(error::corrupt);
    // A full fixed root, or a chain with all that a directory may have.
    if (st == step::end || (st == step::eoc && c.index >= max_dir_entries))
      co_return std::unexpected(error::no_space);
    if (st == step::eoc) {
      auto a = co_await allocate(c.cluster, true);
      if (!a)
        co_return std::unexpected(a.error());
      c.cluster = *a;
      at = slot_at(c);
    }
    const std::byte* s = fast(at.lba, kind::dir, access::read);
    if (s == nullptr) {
      auto r = co_await sector(at.lba, kind::dir, access::read);
      if (!r)
        co_return std::unexpected(r.error());
      s = *r;
    }
    const auto first = std::to_integer<std::uint8_t>(s[at.offset]);
    if (run == total) {
      if (first != 0x00)
        end = at;
      break;
    }
    ended |= first == 0x00;
    if (ended || first == 0xe5) {
      e.slots[run++] = at;
      if (run == total && !ended)
        break;
    } else {
      run = 0;
    }
  }
  if (auto r = co_await set_claims({e.slots.data(), total}, cluster, end, whole); !r)
    co_return std::unexpected(r.error());
  const std::uint8_t sum = short_name_checksum(sn);
  for (std::uint32_t k = 0; k <= lfn_slots; ++k) {
    std::byte* s = fast(e.slots[k].lba, kind::dir, access::write);
    if (s == nullptr) {
      auto r = co_await sector(e.slots[k].lba, kind::dir, access::write);
      if (!r)
        co_return std::unexpected(r.error());
      s = *r;
    }
    std::byte* d = s + e.slots[k].offset;
    if (k == lfn_slots) {
      write_short(d, sn, attributes, cluster, 0);
      break;
    }
    const std::uint32_t seq = lfn_slots - k; // the last part first
    std::memset(d, 0, 32);
    d[0] = std::byte{static_cast<std::uint8_t>(seq | (k == 0 ? 0x40 : 0))};
    d[11] = std::byte{attr::long_name};
    d[13] = std::byte{sum};
    constexpr int at[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    for (std::uint32_t i = 0; i < 13; ++i) {
      const std::size_t u = 13 * (seq - 1) + i;
      const std::uint16_t v = u < n.size ? n.units[u] : u == n.size ? 0 : 0xffff;
      store_le16(d + at[i], v);
    }
  }
  e.sname = sn;
  e.attributes = attributes;
  e.first_cluster = cluster;
  e.slot_count = static_cast<std::uint8_t>(total);
  e.has_long_name = !exact;
  e.name_size = name.size() < e.name.size() ? name.size() : e.name.size();
  std::memcpy(e.name.data(), name.data(), e.name_size);
  co_return e;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::write_fsinfo() {
  // Cleared first: the sector call may evict, and an eviction may sync, which must not
  // come back here.
  fsinfo_dirty_ = false;
  auto s = co_await sector(l_.fsinfo_sector, kind::boot, access::write);
  if (!s) {
    fsinfo_dirty_ = true;
    co_return std::unexpected(s.error());
  }
  store_le32(*s + 488, free_count_);
  store_le32(*s + 492, l_.valid_cluster(next_free_) ? next_free_ : 0xffffffffu);
  // Written now, with the FAT group (a boot-kind sector is in no group of its own).
  for (std::size_t i = 0; i < CacheSectors; ++i)
    if (cache_[i].valid && cache_[i].lba == l_.fsinfo_sector && cache_[i].dirty)
      if (auto r = co_await write_back(i); !r) {
        fsinfo_dirty_ = true; // tried again at the next sync
        co_return std::unexpected(r.error());
      }
  co_return result<void>{};
}

} // namespace vtr::fat
