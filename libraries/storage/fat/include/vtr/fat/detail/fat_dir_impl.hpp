// The bodies of fat::volume's writes (write_bytes, undo_extend), directory entries (write_short,
// to_file, update_entry, hide_new_sizes, show_new_sizes, dir_step, scan_step, search, dir_is_empty,
// walk_to_parent, set_claims, create_entry) and FSInfo. Their declarations and contracts are in
// `../fat.hpp`, which includes this file at its end; included first, it includes fat.hpp, which
// then finishes this file's definitions.
#pragma once

#include <vtr/fat/fat.hpp> // IWYU pragma: keep

namespace vtr::fat {

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::size_t>>
volume<D, CacheSectors, Letters>::write_bytes(file& f, std::uint64_t offset,
                                              std::span<std::byte> data, bool zeros_only) {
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

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::undo_extend(file& f, std::uint32_t old_first,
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

template <io::block_device D, std::size_t CacheSectors, class Letters>
void volume<D, CacheSectors, Letters>::write_short(std::byte* p, const short_name& n,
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

template <io::block_device D, std::size_t CacheSectors, class Letters>
file volume<D, CacheSectors, Letters>::to_file(const entry_record& e) const noexcept {
  file f;
  f.first_cluster = e.first_cluster;
  f.size = e.is_dir() ? 0 : e.size;
  f.attributes = e.attributes;
  f.entry = e.where();
  f.may_be_deleted = e.may_be_deleted;
  f.mount = mount_number_;
  return f;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::update_entry(const file& f) {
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

template <io::block_device D, std::size_t CacheSectors, class Letters>
bool volume<D, CacheSectors, Letters>::hide_new_sizes() noexcept {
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

template <io::block_device D, std::size_t CacheSectors, class Letters>
void volume<D, CacheSectors, Letters>::show_new_sizes() noexcept {
  for (const new_file& f : std::span(new_).first(new_count_))
    if (f.size != 0) // its sector is still cached: writing sectors back takes no slot
      store_le32(fast(f.lba, kind::dir, access::write) + f.offset + 28, f.size);
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
auto volume<D, CacheSectors, Letters>::dir_step(dir_cursor& c, slot_pos& p,
                                                std::uint64_t& miss) noexcept -> step {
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

template <io::block_device D, std::size_t CacheSectors, class Letters>
auto volume<D, CacheSectors, Letters>::scan_step(dir_cursor& c, scan_state& s, std::uint64_t& miss,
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
      const std::size_t base = detail::units_a_part * (seq - 1);
      for (std::size_t k = 0; k < detail::units_a_part; ++k)
        s.lfn[base + k] = static_cast<char16_t>(load_le16(d + detail::unit_places[k]));
      s.expect = static_cast<std::uint8_t>(seq - 1);
      continue;
    }
    if (a & attr::volume_id) { // a label, not a file
      s.lfn_ok = false;
      s.lfn_slots = 0;
      continue;
    }
    entry_record& e = s.e;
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
    e.has_long_name = false;
    if (s.lfn_ok && s.expect == 0 && short_name_checksum(e.sname) == s.checksum) {
      std::size_t used = 0;
      while (used < s.lfn_len && s.lfn[used] != 0 && s.lfn[used] != 0xffff)
        ++used;
      s.lfn_len = used;
      e.has_long_name = used != 0 && well_formed(s.long_name());
    }
    e.slot_count = e.has_long_name ? s.lfn_slots : std::uint8_t{0};
    e.slots[e.slot_count++] = p;
    s.lfn_ok = false;
    s.lfn_slots = 0;
    return step::ok;
  }
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
void volume<D, CacheSectors, Letters>::put_name(const scan_state& s, entry_info& out) noexcept {
  out.name_size = s.e.has_long_name ? to_utf8(s.long_name(), out.name) : 0;
  if (out.name_size == 0) // or longer than a name may be
    out.name_size = short_name_text(s.e.sname, s.e.nt_flags, out.name);
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
bool volume<D, CacheSectors, Letters>::matches(const scan_state& s, wanted& what) noexcept {
  if (is_dot(s.e.sname))
    return false;
  if (what.name.empty() ||
      (s.e.has_long_name && same_name<Letters>(s.long_name(), what.name, what.exact)))
    return true;
  char text[13];
  char16_t units[13];
  std::size_t size = 0;
  utf16_reader from({text, short_name_text(s.e.sname, s.e.nt_flags, text)});
  while (from.next(units[size]))
    ++size;
  if (from.bad() || !same_name<Letters>({units, size}, what.name, what.exact))
    return false;
  what.exact = what.exact && !s.e.has_long_name; // which is the name that it has
  return true;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::search(const file& dir, wanted& what,
                                                            entry_record& out) {
  if (!dir.is_dir())
    co_return std::unexpected(error::not_dir);
  dir_cursor c = list(dir);
  scan_state s(out);
  for (;;) {
    std::uint64_t m = 0;
    kind mk = kind::dir;
    const step st = scan_step(c, s, m, mk);
    if (st == step::miss) {
      if (auto r = co_await load_or_pass(c, s, m, mk); !r)
        co_return std::unexpected(r.error());
      continue;
    }
    if (st == step::corrupt)
      co_return std::unexpected(error::corrupt);
    if (st != step::ok)
      co_return std::unexpected(c.damaged != 0 ? error::io : error::not_found);
    if (!matches(s, what))
      continue;
    out.may_be_deleted = c.may_be_deleted;
    if (what.named != nullptr)
      put_name(s, *what.named);
    co_return result<void>{};
  }
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::load_or_pass(dir_cursor& c, scan_state& s,
                                                                  std::uint64_t lba, kind k) {
  const auto there = co_await sector(lba, k, access::read); // not load(): a frame less
  if (there)
    co_return result<void>{};
  if (by_copies_ == nullptr || there.error() != error::io)
    co_return std::unexpected(there.error());
  auto passing = (this->*by_copies_)(lba, nullptr, &c); // two steps: GCC fails on one
  const auto passed = co_await std::move(passing);
  s.drop_long_name();
  co_return passed;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<bool>> volume<D, CacheSectors, Letters>::dir_is_empty(const file& dir) {
  wanted any;
  entry_record entry;
  auto e = co_await search(dir, any, entry);
  if (e)
    co_return false;
  if (e.error() == error::not_found)
    co_return true;
  co_return std::unexpected(e.error());
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::set_claims(std::span<const slot_pos> slots,
                                                                slot_pos end, bool whole) {
  for (std::size_t i = 0; i < slots.size() + (end.lba != 0); ++i) {
    const slot_pos at = i < slots.size() ? slots[i] : end;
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
    if (!behind && first_cluster(p) == 0 && (!name_part || p[11] == std::byte{attr::long_name}))
      continue;
    (void)fast(at.lba, kind::dir, access::write); // marks it dirty: it is there
    if (behind)
      p[0] = std::byte{0};
    if (name_part)
      p[11] = std::byte{attr::long_name};
    store_le16(p + 20, 0);
    store_le16(p + 26, 0);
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

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::free_slots(const file& dir,
                                                                std::uint32_t total,
                                                                entry_record& out, slot_pos& end) {
  dir_cursor c = list(dir);
  std::uint32_t run = 0;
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
      out.slots[run++] = at;
      if (run == total && !ended)
        break;
    } else {
      run = 0;
    }
  }
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::uint32_t>> volume<D, CacheSectors, Letters>::free_tail(const file& dir,
                                                                        const short_name& basis,
                                                                        entry_record& scratch) {
  static_assert(detail::tail_search::most_names == max_dir_entries);
  detail::tail_search search(basis);
  do {
    dir_cursor c = list(dir);
    scan_state s(scratch);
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
        break;
      search.saw(scratch.sname);
    }
  } while (search.look_again());
  if (search.number() == 0)
    co_return std::unexpected(error::no_space);
  co_return search.number();
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>>
volume<D, CacheSectors, Letters>::create_entry(const file& dir, std::string_view name,
                                               std::uint8_t attributes, std::uint32_t cluster,
                                               entry_record& out, bool whole) {
  detail::new_name plan;
  if (!detail::plan_name(name, plan))
    co_return std::unexpected(error::invalid_name);
  const std::uint32_t lfn_slots = (plan.long_units + 12u) / 13;
  short_name sn = plan.basis;
  if (lfn_slots != 0) {
    const auto number = co_await free_tail(dir, plan.basis, out);
    if (!number)
      co_return std::unexpected(number.error());
    sn = with_tail(plan.basis, *number);
  }
  const std::uint32_t total = lfn_slots + 1;
  out = {};
  slot_pos end;
  if (auto r = co_await free_slots(dir, total, out, end); !r)
    co_return r;
  if (auto r = co_await set_claims({out.slots.data(), total}, end, whole); !r)
    co_return r;
  const std::uint8_t sum = short_name_checksum(sn);
  for (std::uint32_t k = 0; k <= lfn_slots; ++k) {
    std::byte* s = fast(out.slots[k].lba, kind::dir, access::write);
    if (s == nullptr) {
      auto r = co_await sector(out.slots[k].lba, kind::dir, access::write);
      if (!r)
        co_return std::unexpected(r.error());
      s = *r;
    }
    std::byte* d = s + out.slots[k].offset;
    if (k == lfn_slots) {
      write_short(d, sn, attributes, cluster, 0);
      break;
    }
    const std::uint32_t seq = lfn_slots - k; // the last part first
    std::memset(d, 0, 32);
    d[0] = std::byte{static_cast<std::uint8_t>(seq | (k == 0 ? 0x40 : 0))};
    d[11] = std::byte{attr::long_name};
    d[13] = std::byte{sum};
    const auto part = detail::name_part(name, seq - 1);
    for (std::size_t i = 0; i < part.size(); ++i)
      store_le16(d + detail::unit_places[i], part[i]);
  }
  out.sname = sn;
  out.attributes = attributes;
  out.first_cluster = cluster;
  out.slot_count = static_cast<std::uint8_t>(total);
  out.has_long_name = lfn_slots != 0;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::write_fsinfo() {
  // Cleared first: the sector call may evict, and an eviction may sync, which must not
  // come back here.
  fsinfo_dirty_ = false;
  auto s = co_await sector(l_.fsinfo_sector, kind::boot, access::overwrite);
  if (!s) {
    fsinfo_dirty_ = true;
    co_return std::unexpected(s.error());
  }
  store_le32(*s, detail::fsinfo_lead); // all of it, unread: the rest is zeros by the format
  store_le32(*s + 484, detail::fsinfo_struct);
  store_le32(*s + 488, free_count_);
  store_le32(*s + 492, l_.valid_cluster(next_free_) ? next_free_ : 0xffffffffu);
  store_le32(*s + 508, detail::fsinfo_trail);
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
