// The bodies of exfat::volume's writes (write_bytes) and entry sets (to_file, gather,
// put_entries, fill_stream, update_entry, delete_set, second_set, drop_first, dir_step, search,
// dir_is_empty, locate, free_run, grow_dir, create_entry and its parts). Their declarations and
// contracts are in `../exfat.hpp`, which includes this file at its end; included first,
// it includes exfat.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/exfat/exfat.hpp> // IWYU pragma: keep

namespace vtr::exfat {

template <io::block_device D, std::size_t CacheSectors>
task<result<std::size_t>> volume<D, CacheSectors>::write_bytes(file& f, std::uint64_t offset,
                                                               std::span<std::byte> data) {
  if (!f.writable)
    co_return std::unexpected(error::read_only);
  if (auto w = may_write(); !w)
    co_return std::unexpected(w.error());
  if (f.is_dir())
    co_return std::unexpected(error::is_dir);
  if (offset > max_offset)
    co_return std::unexpected(error::too_large);
  if (data.empty())
    co_return std::size_t{0};
  const std::uint64_t end = offset + data.size();
  const std::uint64_t need = clusters_for(end);
  if (need > l_.cluster_count)
    co_return std::unexpected(error::no_space);
  if (need > f.clusters)
    if (auto r = co_await grow(f, static_cast<std::uint32_t>(need), false); !r)
      co_return std::unexpected(r.error());
  // Zero the gap between the valid data and the write, then the data: in runs of whole sectors,
  // the others through the cache.
  const std::uint64_t valid = f.valid < f.size ? f.valid : f.size;
  std::uint64_t pos = valid < offset ? valid : offset;
  std::size_t done = 0;
  while (pos < offset || done < data.size()) {
    const bool gap = pos < offset;
    if (!gap)
      pos = offset + done;
    std::uint32_t c = 0;
    for (;;) {
      std::uint64_t m = 0;
      const step st = cluster_step(f, cluster_index(pos), c, m);
      if (st == step::ok)
        break;
      if (st != step::miss)
        co_return std::unexpected(error::corrupt);
      if (auto r = co_await load(m, kind::alloc); !r)
        co_return std::unexpected(r.error());
    }
    const std::uint64_t in_cluster = pos & (l_.cluster_bytes - 1);
    const std::uint64_t lba = l_.cluster_sector(c) + (in_cluster >> l_.sector_shift);
    const std::uint32_t in_sector = static_cast<std::uint32_t>(in_cluster & (ss_ - 1));
    const auto rest = data.subspan(done);
    if (const std::uint32_t run = gap ? 0 : run_at(f, pos, c, lba, rest, block::direction::write)) {
      const auto bytes = rest.first(std::size_t{run} * ss_);
      flush_.written(); // before a bitmap, FAT or directory sector that names these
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
    const std::uint64_t left = gap ? offset - pos : rest.size();
    if (n > left)
      n = left;
    // A whole sector written, or one past the valid data: nothing in it to keep.
    const bool whole = in_sector == 0 && n == ss_;
    const bool beyond = pos - in_sector >= valid;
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
    f.size = end;
  if (end > f.valid)
    f.valid = end;
  f.attributes |= attr::archive;
  if (auto r = co_await update_entry(f); !r)
    co_return std::unexpected(r.error());
  co_return done;
}

template <io::block_device D, std::size_t CacheSectors>
file volume<D, CacheSectors>::to_file(const entry_record& e) const noexcept {
  file f;
  f.first_cluster = e.first_cluster;
  f.size = e.size;
  f.valid = e.valid;
  f.attributes = e.attributes;
  f.writable = (e.attributes & attr::read_only) == 0;
  f.contiguous = e.contiguous;
  f.create_time = e.create_time;
  const std::uint64_t n = e.first_cluster == 0 ? 0 : clusters_for(e.size);
  f.clusters = n > l_.cluster_count ? l_.cluster_count + 1 : static_cast<std::uint32_t>(n);
  if (f.is_dir() && f.size > max_dir_bytes) // past the limit: what is there is not read
    f.size = f.valid = max_dir_bytes;
  f.slots = e.slots;
  f.slot_count = e.slot_count;
  f.may_be_deleted = e.may_be_deleted;
  f.mount = mount_number_;
  return f;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::gather(const set_places& slots, std::uint8_t count,
                                                   set_bytes& buf) {
  for (int attempt = 0; attempt < 8; ++attempt) {
    bool all = true;
    for (std::uint8_t i = 0; i < count && all; ++i) {
      const std::byte* s = fast(slots[i].lba, kind::dir, access::read);
      if (s == nullptr) {
        if (auto r = co_await load(slots[i].lba, kind::dir); !r)
          co_return r;
        all = false;
      } else {
        std::memcpy(buf.data() + 32 * i, s + slots[i].offset, 32);
      }
    }
    if (all)
      co_return result<void>{};
  }
  co_return std::unexpected(error::corrupt); // cannot happen with four sectors or more
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::put_entries(const set_places& slots, std::uint8_t from,
                                                        std::uint8_t to, const set_bytes& buf) {
  for (int attempt = 0; attempt < 8; ++attempt) {
    const std::uint64_t missing = not_cached(slots, from, to);
    if (missing == 0) {
      for (std::uint8_t i = from; i < to; ++i)
        std::memcpy(fast(slots[i].lba, kind::dir, access::write) + slots[i].offset,
                    buf.data() + 32 * i, 32);
      co_return result<void>{};
    }
    if (auto r = co_await load(missing, kind::dir); !r)
      co_return r;
  }
  co_return std::unexpected(error::corrupt); // cannot happen with four sectors or more
}

template <io::block_device D, std::size_t CacheSectors>
std::uint64_t volume<D, CacheSectors>::not_cached(const set_places& slots, std::uint8_t from,
                                                  std::uint8_t to) noexcept {
  for (std::uint8_t i = from; i < to; ++i)
    if (fast(slots[i].lba, kind::dir, access::read) == nullptr)
      return slots[i].lba;
  return 0;
}

template <io::block_device D, std::size_t CacheSectors>
template <class From>
void volume<D, CacheSectors>::fill_stream(std::byte* stream, const From& from) noexcept {
  std::uint8_t flags = 1; // AllocationPossible
  if (from.contiguous && from.first_cluster != 0)
    flags |= 2; // NoFatChain
  stream[1] = std::byte{flags};
  store_le64(stream + 8, from.valid);
  store_le32(stream + 20, from.first_cluster);
  store_le64(stream + 24, from.size);
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::update_entry(file& f) {
  if (f.root || f.system)
    co_return result<void>{};
  set_bytes buf;
  if (auto r = co_await gather(f.slots, f.slot_count, buf); !r)
    co_return r;
  if (std::to_integer<std::uint8_t>(buf[0]) != entry_type::file ||
      std::to_integer<std::uint8_t>(buf[32]) != entry_type::stream)
    co_return std::unexpected(error::corrupt); // the set changed under the handle
  store_le16(buf.data() + 4, f.attributes);
  store_le32(buf.data() + 12, time_);
  fill_stream(buf.data() + 32, f);
  store_le16(buf.data() + 2, set_checksum({buf.data(), std::size_t{f.slot_count} * 32}));
  co_return co_await put_entries(f.slots, 0, 2, buf);
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::delete_set(const set_places& slots,
                                                       std::uint8_t count) {
  for (int attempt = 0; attempt < 8; ++attempt) {
    const std::uint64_t missing = not_cached(slots, 0, count);
    if (missing == 0) {
      clear_in_use(slots, count);
      co_return result<void>{};
    }
    if (auto r = co_await load(missing, kind::dir); !r)
      co_return r;
  }
  co_return std::unexpected(error::corrupt); // cannot happen with four sectors or more
}

template <io::block_device D, std::size_t CacheSectors>
void volume<D, CacheSectors>::clear_in_use(const set_places& slots, std::uint8_t count) noexcept {
  for (std::uint8_t i = 0; i < count; ++i)
    fast(slots[i].lba, kind::dir, access::write)[slots[i].offset] &= std::byte{0x7f};
}

template <io::block_device D, std::size_t CacheSectors>
volume<D, CacheSectors>::second_set::~second_set() {
  if (of == nullptr)
    return;
  // Only in the cache as long as every sector of it waits to be written.
  for (std::uint8_t i = 0; i < count && !tried; ++i) {
    bool waits = false;
    for (const cache_entry& e : of->cache_)
      waits = waits || (e.valid && e.dirty && !e.unflushed && e.lba == slots[i].lba);
    tried = !waits;
  }
  if (tried)
    of->require_repair();
  else
    of->clear_in_use(slots, count);
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::drop_first(const set_places& slots, std::uint8_t count,
                                                       second_set& second) {
  auto r = co_await sync();
  second.tried = true;
  if (!r)
    co_return r;
  if (auto d = co_await delete_set(slots, count); !d)
    co_return d;
  if (auto s = co_await sync(); !s)
    co_return s;
  second.of = nullptr;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::dir_step(dir_cursor& c, slot_pos& p, std::uint64_t& miss) noexcept
    -> step {
  if (c.done)
    return step::end;
  if (c.index >= c.dir.size / 32)
    return step::eoc;
  const std::uint64_t byte = c.index * 32;
  std::uint32_t cl = 0;
  if (const step st = cluster_step(c.dir, cluster_index(byte), cl, miss); st != step::ok)
    return st;
  const std::uint64_t in = byte & (l_.cluster_bytes - 1);
  p = {l_.cluster_sector(cl) + (in >> l_.sector_shift), static_cast<std::uint32_t>(in & (ss_ - 1))};
  ++c.index;
  return step::ok;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::search(const file& dir, wanted& what,
                                                   entry_record& out) {
  if (!dir.is_dir())
    co_return std::unexpected(error::not_dir);
  dir_cursor c = list(dir);
  scan_state s(out, what.name);
  for (;;) {
    std::uint64_t m = 0;
    kind mk = kind::dir;
    const step st = scan_step(c, s, m, mk);
    if (st == step::ok) {
      out.may_be_deleted = c.dir.may_be_deleted;
      if (what.named != nullptr)
        what.named->name_size = name_of(s.buf, what.named->name);
      co_return result<void>{};
    }
    if (st == step::corrupt)
      co_return std::unexpected(error::corrupt);
    if (st != step::miss) {
      what.damaged = s.bad_sets;
      co_return std::unexpected(s.wanted_broken ? error::corrupt
                                : s.passed_over ? error::io
                                                : error::not_found);
    }
    const auto loaded = co_await load_or_pass(c, m, mk);
    if (!loaded)
      co_return std::unexpected(loaded.error());
    if (!*loaded)
      s.pass_over();
  }
}

template <io::block_device D, std::size_t CacheSectors>
task<result<bool>> volume<D, CacheSectors>::load_or_pass(dir_cursor& c, std::uint64_t lba, kind k) {
  const auto loaded = co_await load(lba, k);
  if (loaded)
    co_return true;
  if (pass_over_ == nullptr || loaded.error() != error::io)
    co_return std::unexpected(loaded.error());
  auto passing = (this->*pass_over_)(c, k);
  const auto passed = co_await std::move(passing);
  if (!passed)
    co_return std::unexpected(passed.error());
  co_return false;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::pass_over(dir_cursor& c, kind of) {
  const auto same = co_await answers(l_.from_backup ? 12 : 0); // the one that the mount took
  if (same) {
    c.index = (c.index | (ss_ / 32 - 1)) + 1;
    c.done = of != kind::dir;
    c.dir.may_be_deleted = true; // the end mark may have been in it
  }
  co_return same;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<bool>> volume<D, CacheSectors>::dir_is_empty(const file& dir) {
  wanted any;
  entry_record entry;
  auto e = co_await search(dir, any, entry);
  if (e)
    co_return false;
  if (e.error() == error::not_found)
    co_return any.damaged == 0; // a repair may bring those back
  co_return std::unexpected(e.error());
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::locate(std::string_view path, file& dir, wanted& what,
                                                   entry_record& out) {
  dir = root();
  if (what.up != nullptr)
    *what.up = root();
  what.name = {};
  if (dev_ == nullptr) // the cache may still have what an earlier mount read
    co_return std::unexpected(error::invalid_argument);
  for (std::size_t at = 0;;) {
    // Not find(): it calls memchr, which freestanding runtimes lack; nor substr(), which can throw.
    while (at < path.size() && path[at] == '/')
      ++at;
    if (at == path.size())
      co_return result<void>{};
    const std::size_t from = at;
    while (at < path.size() && path[at] != '/')
      ++at;
    const std::string_view part{path.data() + from, at - from};
    while (at < path.size() && path[at] == '/')
      ++at;
    const bool last = at == path.size();
    what.name = part;
    const std::size_t units = utf16_size(part);
    result<void> r = std::unexpected(error::invalid_name);
    if (units != 0 && units <= max_name_units && part != "." && part != "..")
      r = co_await search(dir, what, out);
    if (last)
      co_return r;
    if (r && !out.is_dir())
      r = std::unexpected(error::not_dir);
    if (r && what.forbid != 0 && out.first_cluster == what.forbid)
      r = std::unexpected(error::invalid_argument);
    if (!r) {
      what.name = {};
      co_return r;
    }
    if (what.up != nullptr)
      *what.up = dir;
    dir = to_file(out);
  }
}

template <io::block_device D, std::size_t CacheSectors>
task<result<bool>> volume<D, CacheSectors>::free_run(const file& dir, const file* up,
                                                     std::uint8_t total, set_places& slots,
                                                     bool may_grow) {
  const bool one_sector = std::uint32_t{total} * 32 <= ss_;
  dir_cursor place = list(dir);
  std::uint8_t run = 0;
  bool ended = false; // the end mark was met: what follows it is no entry
  for (;;) {
    slot_pos p;
    std::uint64_t m = 0;
    const step st = dir_step(place, p, m);
    if (st == step::miss) {
      if (auto r = co_await load(m, kind::alloc); !r)
        co_return std::unexpected(r.error());
      continue;
    }
    if (st == step::corrupt)
      co_return std::unexpected(error::corrupt);
    if (st == step::eoc) { // grow the directory by a zeroed cluster
      if (run == total)
        co_return true;
      if (!may_grow)
        co_return false;
      if (place.dir.size + l_.cluster_bytes > max_dir_bytes)
        co_return std::unexpected(error::no_space);
      if (auto r = co_await grow_dir(place.dir, up); !r)
        co_return std::unexpected(r.error());
      continue;
    }
    if (st != step::ok)
      co_return std::unexpected(error::corrupt);
    const std::byte* s = fast(p.lba, kind::dir, access::read);
    if (s == nullptr) {
      auto r = co_await sector(p.lba, kind::dir, access::read);
      if (!r)
        co_return std::unexpected(r.error());
      s = *r;
    }
    auto type = std::to_integer<std::uint8_t>(s[p.offset]);
    if (ended && type != entry_type::end) { // left there by a cut: no part of the directory
      if (auto r = co_await end_at(p); !r)
        co_return std::unexpected(r.error());
      type = entry_type::end;
    }
    if (run == total) // `p` is the new end
      co_return true;
    ended = ended || type == entry_type::end;
    if (one_sector && p.offset == 0 && run != 0) {
      // The set does not fit in the rest of the sector: start it in the next one. Free
      // entries left behind that are end markers (type 0) become unused entries (a
      // deleted file entry), or a scan would end before the set.
      for (std::uint8_t k = 0; k < run; ++k) {
        std::byte* z = fast(slots[k].lba, kind::dir, access::read);
        if (z == nullptr) {
          auto r = co_await sector(slots[k].lba, kind::dir, access::read);
          if (!r)
            co_return std::unexpected(r.error());
          z = *r;
        }
        if (z[slots[k].offset] == std::byte{entry_type::end}) {
          z = fast(slots[k].lba, kind::dir, access::write);
          z[slots[k].offset] = std::byte{entry_type::file & 0x7f};
        }
      }
      run = 0;
    }
    if (!(type & entry_type::in_use)) {
      slots.put(run++, p, l_.sector_shift);
      if (run == total && !ended)
        co_return true;
    } else {
      run = 0;
    }
  }
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::end_at(slot_pos p) {
  auto s = co_await sector(p.lba, kind::dir, access::write);
  if (!s)
    co_return std::unexpected(s.error());
  (*s)[p.offset] = std::byte{entry_type::end};
  co_return co_await sync();
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::grow_dir(file& d, const file* up) {
  set_bytes buf;
  set_places slots;
  bool found = false;
  if (!d.root) {
    if (auto r = co_await gather(d.slots, d.slot_count, buf); !r)
      co_return r;
    if (std::to_integer<std::uint8_t>(buf[0]) != entry_type::file ||
        std::to_integer<std::uint8_t>(buf[32]) != entry_type::stream)
      co_return std::unexpected(error::corrupt);
    if (up != nullptr) { // before the cluster: what fails here costs none
      auto run = co_await free_run(*up, nullptr, d.slot_count, slots, up->root);
      if (!run)
        co_return std::unexpected(run.error());
      found = *run;
    }
  }
  if (auto r = co_await grow(d, d.clusters + 1, true); !r)
    co_return r;
  d.size += l_.cluster_bytes;
  d.valid = d.size;
  if (d.root) {
    root_.first_cluster = d.first_cluster;
    root_.clusters = d.clusters;
    root_.size = root_.valid = d.size;
    co_return result<void>{};
  }
  if (!found)
    co_return co_await update_entry(d);
  store_le32(buf.data() + 12, time_);
  fill_stream(buf.data() + 32, d);
  store_le16(buf.data() + 2, set_checksum({buf.data(), std::size_t{d.slot_count} * 32}));
  if (auto r = co_await put_entries(slots, 0, d.slot_count, buf); !r)
    co_return r;
  second_set second{this, slots, d.slot_count};
  if (auto r = co_await drop_first(d.slots, d.slot_count, second); !r)
    co_return r;
  d.slots = slots;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::create_entry(const file& dir, const file* up,
                                                         std::string_view name, new_entry& entry,
                                                         entry_record& out) {
  const std::size_t units = new_name_size(name);
  if (units == 0)
    co_return std::unexpected(error::invalid_name);
  const auto total = static_cast<std::uint8_t>(2 + (units + units_an_entry - 1) / units_an_entry);
  if (auto r = co_await free_run(dir, up, total, out.slots, true); !r)
    co_return std::unexpected(r.error());
  // Once the slots are found, and before its entry exists.
  if (entry.new_directory)
    if (auto r = co_await take_directory(entry); !r)
      co_return r;
  out.attributes = entry.attributes;
  out.first_cluster = entry.first_cluster;
  out.size = entry.size;
  out.valid = entry.valid;
  out.contiguous = entry.contiguous && entry.first_cluster != 0;
  out.hash_ok = true;
  out.create_time = entry.keep_times ? entry.create_time : time_;
  out.modify_time = entry.keep_times ? entry.modify_time : time_;
  out.slot_count = total;
  auto r = co_await put_set(name, out);
  if (!r && entry.new_directory)
    (void)co_await bit_put(entry.first_cluster, false);
  co_return r;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::take_directory(new_entry& entry) {
  file directory; // without entries: exFAT has no "." or ".."
  if (auto r = co_await grow(directory, 1, true); !r)
    co_return r;
  entry.first_cluster = directory.first_cluster;
  entry.contiguous = directory.contiguous;
  entry.size = entry.valid = l_.cluster_bytes;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::put_set(std::string_view name,
                                                    const entry_record& out) {
  set_bytes buf{};
  std::byte* const first = buf.data();
  first[0] = std::byte{entry_type::file};
  first[1] = std::byte{static_cast<std::uint8_t>(out.slot_count - 1)};
  store_le16(first + 4, out.attributes);
  store_le32(first + 8, out.create_time);
  store_le32(first + 12, out.modify_time);
  store_le32(first + 16, time_);
  std::byte* const stream = first + 32;
  stream[0] = std::byte{entry_type::stream};
  fill_stream(stream, out);
  for (std::uint8_t k = 2; k < out.slot_count; ++k)
    first[32 * k] = std::byte{entry_type::name};
  utf16_reader from(name);
  std::uint8_t units = 0;
  for (char16_t unit = 0; from.next(unit); ++units)
    store_le16(first + unit_place(units), unit);
  stream[3] = std::byte{units};
  store_le16(stream + 4, hash_of(buf));
  store_le16(first + 2, set_checksum({first, std::size_t{out.slot_count} * 32}));
  co_return co_await put_entries(out.slots, 0, out.slot_count, buf);
}

} // namespace vtr::exfat
