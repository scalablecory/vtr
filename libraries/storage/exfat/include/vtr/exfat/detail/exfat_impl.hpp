// The bodies of parse_boot_sector and of exfat::volume's mount, unmount, sync, path and
// file operations (stat, open, mkdir, remove, rename, next, read, truncate). Their
// declarations and contracts are in `../exfat.hpp`, which includes this file at its end;
// included first, it includes exfat.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/exfat/exfat.hpp> // IWYU pragma: keep

namespace vtr::exfat {

namespace detail {
// Whether a sector of 512 bytes or more has exFAT's FileSystemName (3.1.2).
constexpr bool names_exfat(std::span<const std::byte> s) noexcept {
  constexpr char name[] = "EXFAT   ";
  for (std::size_t i = 0; i < 8; ++i)
    if (s[3 + i] != static_cast<std::byte>(name[i]))
      return false;
  return true;
}
// Whether it is a boot sector with FAT32's BS_FilSysType, as each system that formats writes it.
constexpr bool names_fat32(std::span<const std::byte> s) noexcept {
  constexpr char name[] = "FAT32   ";
  bool same = s[510] == std::byte{0x55} && s[511] == std::byte{0xaa};
  for (std::size_t i = 0; i < 8; ++i)
    same = same && s[82 + i] == static_cast<std::byte>(name[i]);
  return same;
}
} // namespace detail

constexpr result<layout> parse_boot_sector(std::span<const std::byte> s, std::uint32_t block_size,
                                           std::uint64_t device_blocks) noexcept {
  if (s.size() < 512)
    return std::unexpected(error::not_exfat);
  const auto b = [&](std::size_t i) { return std::to_integer<std::uint8_t>(s[i]); };
  if (b(0) != 0xeb || b(1) != 0x76 || b(2) != 0x90 || b(510) != 0x55 || b(511) != 0xaa ||
      !detail::names_exfat(s))
    return std::unexpected(error::not_exfat);
  for (int i = 11; i < 64; ++i) // MustBeZero: not a FAT BPB
    if (b(i) != 0)
      return std::unexpected(error::not_exfat);
  layout l;
  l.sector_shift = b(108);
  const std::uint32_t spc_shift = b(109);
  if (l.sector_shift < 9 || l.sector_shift > 12 || spc_shift > 25 - l.sector_shift)
    return std::unexpected(error::not_exfat);
  l.sector_size = 1u << l.sector_shift;
  l.sectors_per_cluster = 1u << spc_shift;
  l.cluster_shift = l.sector_shift + spc_shift;
  l.cluster_bytes = l.cluster_shift < 32 ? 1u << l.cluster_shift : 0;
  if (l.sector_size != block_size)
    return std::unexpected(error::unsupported);
  l.partition_offset = load_le64(s.data() + 64);
  l.volume_length = load_le64(s.data() + 72);
  l.fat_offset = load_le32(s.data() + 80);
  l.fat_length = load_le32(s.data() + 84);
  l.heap_offset = load_le32(s.data() + 88);
  l.cluster_count = load_le32(s.data() + 92);
  l.root_cluster = load_le32(s.data() + 96);
  l.serial = load_le32(s.data() + 100);
  l.revision = load_le16(s.data() + 104);
  l.flags = load_le16(s.data() + 106);
  l.num_fats = b(110);
  l.percent_in_use = b(112);
  if (l.volume_length < (std::uint64_t{1} << (20 - l.sector_shift)) ||
      l.volume_length > device_blocks)
    return std::unexpected(error::not_exfat);
  if (l.num_fats != 1 && l.num_fats != 2)
    return std::unexpected(error::not_exfat);
  l.active_fat = (l.flags & volume_flag::active_fat) ? 1 : 0;
  if (l.active_fat >= l.num_fats)
    return std::unexpected(error::not_exfat);
  const std::uint64_t fats_end =
      std::uint64_t{l.fat_offset} + std::uint64_t{l.fat_length} * l.num_fats;
  if (l.fat_offset < 24 || l.fat_length == 0 || fats_end > l.heap_offset || l.cluster_count == 0 ||
      l.cluster_count > 0xfffffff5u)
    return std::unexpected(error::not_exfat);
  if ((std::uint64_t{l.fat_length} << l.sector_shift) < (std::uint64_t{l.cluster_count} + 2) * 4)
    return std::unexpected(error::not_exfat);
  if (std::uint64_t{l.heap_offset} + (std::uint64_t{l.cluster_count} << spc_shift) >
      l.volume_length)
    return std::unexpected(error::not_exfat);
  if (!l.valid_cluster(l.root_cluster))
    return std::unexpected(error::not_exfat);
  if ((l.revision >> 8) != 1)
    return std::unexpected(error::unsupported);
  return l;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::mount_with(D& dev, std::span<std::byte> cache,
                                                       std::span<std::uint32_t> upcase,
                                                       mount_options o, copy_use copies) {
  if (dev_ != nullptr)
    co_return std::unexpected(error::invalid_argument);
  const io::block_geometry disk = dev.geometry();
  if (cache.size() < CacheSectors * disk.block_size ||
      reinterpret_cast<std::uintptr_t>(cache.data()) % disk.buffer_alignment)
    co_return std::unexpected(error::invalid_argument);
  dev_ = &dev;
  ++mount_number_; // what root() gave before is no handle of this mount
  if (copies != copy_use::read)
    pass_over_ = nullptr;
  // Every way out but the last, an exception's too: not mounted, and mount() may be called again.
  struct forget {
    D** device;
    ~forget() {
      if (device != nullptr)
        *device = nullptr;
    }
  } unless_mounted{&dev_};
  mem_ = cache;
  ss_ = disk.block_size;
  limits_ = {.sector_bytes = ss_,
             .max_sectors = disk.max_transfer_blocks,
             .alignment = disk.buffer_alignment};
  for (auto& e : cache_)
    e = {};
  closing_ = marked_dirty_ = set_dirty_flag_ = was_dirty_ = false;
  flush_ = block::flush_state(disk.volatile_cache);
  l_ = {};
  ro_ = true; // nothing is written before the volume is checked
  label_size_ = 0;
  // The main boot region, or the backup.
  result<layout> parsed = std::unexpected(error::not_exfat);
  error why = error::not_exfat; // what is wrong with the main one
  for (std::uint64_t base = 0;; base = 12) {
    parsed = co_await boot_region(base, disk.block_count);
    if (parsed || base != 0)
      break;
    why = parsed.error();
    if (!co_await backup_counts(why))
      break;
  }
  if (!parsed)
    co_return std::unexpected(why);
  if (parsed->from_backup && parsed->num_fats != 1) // which FAT is in use only the main one says
    co_return std::unexpected(error::unsupported);
  l_ = *parsed;
  // The root directory's size is its chain's length.
  root_ = {};
  root_.root = true;
  root_.mount = mount_number_;
  root_.attributes = attr::directory;
  root_.first_cluster = l_.root_cluster;
  result<std::uint32_t> n = std::uint32_t{0};
  for (unsigned reads = 0; reads < 3; ++reads) {
    // To save files it is as long as it may be: a scan ends at the end mark, or where it needs the
    // sector of the FAT that is lost, and then says so (load_or_pass()). Not after one read that
    // failed once: a root without an end mark would then seem to be damaged.
    if (reads == 2)
      n = static_cast<std::uint32_t>(
          std::min<std::uint64_t>(max_dir_bytes >> l_.cluster_shift, l_.cluster_count));
    else
      n = co_await chain_length(l_.root_cluster);
    if (n || n.error() != error::io || pass_over_ == nullptr)
      break;
  }
  if (!n)
    co_return std::unexpected(n.error());
  if (std::uint64_t{*n} << l_.cluster_shift > max_dir_bytes)
    co_return std::unexpected(error::corrupt);
  root_.clusters = *n;
  root_.size = root_.valid = std::uint64_t{*n} << l_.cluster_shift;
  if (auto r = co_await read_system_entries(); !r)
    co_return r;
  up_ = upcase_map(upcase);
  if (auto r = co_await load_upcase(); !r) {
    if (pass_over_ == nullptr || r.error() == error::unsupported)
      co_return r;
    up_.clear(); // these are the same on every volume (7.2.5.1)
    for (char16_t letter = u'a'; letter <= u'z'; ++letter)
      (void)up_.add(letter, static_cast<char16_t>(letter - u'a' + u'A'));
  }
  ro_ = o.read_only || disk.read_only;
  if (o.time != 0)
    time_ = o.time;
  next_free_ = 2;
  alloc_tried_ = 0;
  // Whether it was dirty the backup cannot say, so it is taken for that; and the main region, where
  // the mark is, has to be whole before anything is written.
  was_dirty_ = (l_.flags & volume_flag::dirty) != 0 || l_.from_backup;
  needs_repair_ = !ro_ && was_dirty_;
  // The bitmap is unknown (0 clusters) only to who saves files, when the root's sector with its
  // entry is lost: then nothing shows whether the backup still speaks of this disk.
  if (bm_.clusters != 0 && (l_.from_backup || (!ro_ && !was_dirty_))) {
    // The clusters of the bitmap, the up-case table and the root are allocated: one the
    // bitmap calls free would go to the next file, and mkdir zeroes what it takes (P12S-20).
    // A bitmap that cannot be read needs a repair too, which makes it anew.
    auto ok = co_await system_clusters_allocated();
    if (!ok && ok.error() != error::io)
      co_return std::unexpected(ok.error());
    if (ok && !*ok && l_.from_backup) // what the backup speaks of is not there any more
      co_return std::unexpected(why);
    needs_repair_ = !ro_ && (was_dirty_ || !ok || !*ok);
  }
  if (l_.from_backup && copies == copy_use::never) // here, so that mount_from_copies() succeeds
    co_return std::unexpected(error::reads_copy);
  if (!ro_ && !needs_repair_) {
    // The last step: a mount that fails before it leaves the volume clean. One that asks for a
    // repair has written nothing; the repair marks the volume.
    if (auto r = co_await write_flags(static_cast<std::uint16_t>(l_.flags | volume_flag::dirty));
        !r)
      co_return r;
    set_dirty_flag_ = marked_dirty_ = true;
  }
  unless_mounted.device = nullptr;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::unmount() {
  if (dev_ == nullptr)
    co_return std::unexpected(error::invalid_argument);
  if (!ro_) {
    if (auto r = co_await sync(); !r)
      co_return r;
    closing_ = closing_ || set_dirty_flag_;
    if (set_dirty_flag_)
      if (auto r = co_await write_flags(static_cast<std::uint16_t>(l_.flags & ~volume_flag::dirty));
          !r)
        co_return r;
  }
  abandon(); // with nothing left to write
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::sync() {
  if (dev_ == nullptr)
    co_return std::unexpected(error::invalid_argument);
  if (ro_)
    co_return result<void>{};
  flush_.unanswered(std::span<cache_entry>(cache_));
  if (flush_.lost())
    co_return std::unexpected(error::writes_lost);
  ++stats_.syncs;
  for (kind k : {kind::data, kind::alloc, kind::dir}) {
    for (std::size_t i = 0; i < CacheSectors; ++i) {
      cache_entry& e = cache_[i];
      if (!e.valid || !e.dirty || group(e) != k)
        continue;
      if (auto r = co_await write_back(i); !r)
        co_return r;
    }
    if (flush_.needed()) {
      ++stats_.flushes;
      auto request = dev_->flush(); // one whose frame is refused here was not asked for
      flush_.asked();
      const auto answer = co_await std::move(request);
      if (auto r = flush_answered(answer.has_value()); !r)
        co_return r;
    }
  }
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<entry_info>> volume<D, CacheSectors>::stat(std::string_view path) {
  file dir;
  entry_info entry;
  wanted what{.named = &entry};
  if (auto r = co_await locate(path, dir, what, entry); !r)
    co_return std::unexpected(r.error());
  if (what.name.empty())
    co_return std::unexpected(error::invalid_argument); // the root has no entry
  co_return entry;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<file>> volume<D, CacheSectors>::open(std::string_view path, open_mode m) {
  if (m.create || m.truncate)
    if (auto w = may_write(); !w)
      co_return std::unexpected(w.error());
  file dir, up;
  entry_record entry;
  wanted what{.up = &up};
  auto there = co_await locate(path, dir, what, entry);
  if (there && what.name.empty())
    co_return root();
  if (!there && there.error() == error::not_found && m.create && !what.name.empty()) {
    new_entry fresh;
    fresh.attributes = attr::archive;
    there = co_await create_entry(dir, &up, what.name, fresh, entry);
  } else if (there && m.create && m.exclusive) {
    there = std::unexpected(error::exists);
  }
  if (!there)
    co_return std::unexpected(there.error());
  file f = to_file(entry);
  f.writable = f.writable && m.write;
  if (m.truncate && !f.is_dir() && f.size != 0)
    if (auto r = co_await truncate(f, 0); !r)
      co_return std::unexpected(r.error());
  co_return f;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<file>> volume<D, CacheSectors>::open_existing(std::string_view path, bool write) {
  file dir;
  entry_record entry;
  wanted what;
  if (auto there = co_await locate(path, dir, what, entry); !there)
    co_return std::unexpected(there.error());
  if (what.name.empty())
    co_return root();
  file f = to_file(entry);
  f.writable = f.writable && write;
  co_return f;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<file>> volume<D, CacheSectors>::mkdir(std::string_view path) {
  if (auto w = may_write(); !w)
    co_return std::unexpected(w.error());
  file dir, up;
  entry_record entry;
  wanted what{.up = &up};
  if (auto there = co_await locate(path, dir, what, entry); there)
    co_return std::unexpected(error::exists);
  else if (there.error() != error::not_found || what.name.empty()) // empty: no such directory
    co_return std::unexpected(there.error());
  new_entry fresh;
  fresh.attributes = attr::directory;
  fresh.new_directory = true;
  if (auto r = co_await create_entry(dir, &up, what.name, fresh, entry); !r)
    co_return std::unexpected(r.error());
  co_return to_file(entry);
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::remove(std::string_view path) {
  if (auto w = may_write(); !w)
    co_return w;
  file f; // its directory, until it is found
  entry_record entry;
  wanted what;
  if (auto r = co_await locate(path, f, what, entry); !r)
    co_return r;
  if (what.name.empty())
    co_return std::unexpected(error::invalid_argument);
  f = to_file(entry);
  if (f.is_dir()) {
    auto empty = co_await dir_is_empty(f);
    if (!empty)
      co_return std::unexpected(empty.error());
    if (!*empty)
      co_return std::unexpected(error::not_empty);
  }
  if (auto r = co_await delete_set(f.slots, f.slot_count); !r)
    co_return r;
  if (auto r = co_await sync(); !r)
    co_return r;
  co_return co_await release_tail(f, 0);
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::rename(std::string_view from, std::string_view to) {
  if (auto w = may_write(); !w)
    co_return w;
  file dir, up; // of the new name, in the end
  entry_record old, made;
  wanted what;
  if (auto r = co_await locate(from, dir, what, old); !r)
    co_return r;
  if (what.name.empty())
    co_return std::unexpected(error::invalid_argument);
  // A directory cannot move into itself or below it.
  what = {.up = &up, .forbid = old.is_dir() ? old.first_cluster : 0};
  auto there = co_await locate(to, dir, what, made);
  if (there && what.name.empty())
    co_return std::unexpected(error::invalid_argument);
  if (there &&
      (made.slots[0].lba != old.slots[0].lba || made.slots[0].offset != old.slots[0].offset))
    co_return std::unexpected(error::exists);
  if (!there && (there.error() != error::not_found || what.name.empty()))
    co_return there;
  new_entry moved;
  moved.attributes = old.attributes;
  moved.first_cluster = old.first_cluster;
  moved.size = old.size;
  moved.valid = old.valid;
  moved.contiguous = old.contiguous;
  moved.create_time = old.create_time;
  moved.modify_time = old.modify_time;
  moved.keep_times = true;
  if (auto r = co_await create_entry(dir, &up, what.name, moved, made); !r)
    co_return r;
  second_set second{this, made.slots, made.slot_count};
  co_return co_await drop_first(old.slots, old.slot_count, second);
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::next(dir_cursor& c, entry_info& out) {
  if (dev_ == nullptr || c.dir.mount != mount_number_)
    co_return std::unexpected(error::invalid_argument);
  if (!c.dir.is_dir())
    co_return std::unexpected(error::not_dir);
  scan_state s(out);
  for (;;) {
    std::uint64_t m = 0;
    kind mk = kind::dir;
    switch (scan_step(c, s, m, mk)) {
    case step::miss: {
      const auto loaded = co_await load_or_pass(c, m, mk);
      if (!loaded)
        co_return std::unexpected(loaded.error());
      if (!*loaded)
        s.pass_over();
      continue;
    }
    case step::corrupt:
      co_return std::unexpected(error::corrupt);
    case step::ok:
      c.damaged += s.bad_sets;
      out.name_size = name_of(s.buf, out.name);
      out.may_be_deleted = c.dir.may_be_deleted;
      co_return result<void>{};
    default:
      c.damaged += s.bad_sets;
      co_return std::unexpected(error::not_found);
    }
  }
}

template <io::block_device D, std::size_t CacheSectors>
task<std::pair<result<std::size_t>, vtr::lease>>
volume<D, CacheSectors>::read(file& f, std::uint64_t offset, vtr::lease l) {
  using out = std::pair<result<std::size_t>, vtr::lease>;
  if (f.is_dir())
    co_return out{std::unexpected(error::is_dir), std::move(l)};
  if (l.empty() || f.mount != mount_number_)
    co_return out{std::unexpected(error::invalid_argument), std::move(l)};
  if (offset >= f.size)
    co_return out{std::size_t{0}, std::move(l)};
  std::uint64_t left = f.size - offset;
  if (left > l.tailroom())
    left = l.tailroom();
  std::size_t done = 0;
  const std::uint64_t valid = f.valid < f.size ? f.valid : f.size;
  while (done < left) {
    const std::uint64_t pos = offset + done;
    if (pos >= valid) { // past the valid data: zeros, no I/O
      // A length that the volume has no room for is damage (7.6.7), and would give zeros for days.
      if (clusters_for(f.size) > l_.cluster_count)
        co_return out{std::unexpected(error::corrupt), std::move(l)};
      const auto n = static_cast<std::uint32_t>(left - done);
      std::memset(l.append(n).data(), 0, n);
      done += n;
      break;
    }
    std::uint32_t c = 0;
    for (;;) {
      std::uint64_t m = 0;
      const step st = cluster_step(f, cluster_index(pos), c, m);
      if (st == step::ok)
        break;
      if (st != step::miss)
        co_return out{std::unexpected(error::corrupt), std::move(l)};
      if (auto r = co_await load(m, kind::alloc); !r)
        co_return out{std::unexpected(r.error()), std::move(l)};
    }
    const std::uint64_t in_cluster = pos & (l_.cluster_bytes - 1);
    const std::uint64_t lba = l_.cluster_sector(c) + (in_cluster >> l_.sector_shift);
    const std::uint32_t in_sector = static_cast<std::uint32_t>(in_cluster & (ss_ - 1));
    // Only valid data comes from the device: past it is what the clusters held before.
    const std::uint64_t held = left - done < valid - pos ? left - done : valid - pos;
    const std::uint64_t n = held < ss_ - in_sector ? held : ss_ - in_sector;
    const std::byte* s = fast(lba, kind::data, access::read);
    if (s == nullptr) {
      const auto rest = l.spare().first(static_cast<std::size_t>(held));
      if (const std::uint32_t run = run_at(f, pos, c, lba, rest, block::direction::read)) {
        // Lent apart from `l`, which holds only what was read, also after a failure.
        const std::size_t bytes = std::size_t{run} * ss_;
        stats_.sector_reads += run;
        const bool filled =
            co_await block::transfer(*dev_, block::direction::read, lba, run, rest.first(bytes));
        if (!filled)
          co_return out{std::unexpected(error::io), std::move(l)};
        (void)l.append(static_cast<std::uint32_t>(bytes));
        done += bytes;
        continue;
      }
      auto r = co_await sector(lba, kind::data, access::read);
      if (!r)
        co_return out{std::unexpected(r.error()), std::move(l)};
      s = *r;
    }
    std::memcpy(l.append(static_cast<std::uint32_t>(n)).data(), s + in_sector,
                static_cast<std::size_t>(n));
    done += static_cast<std::size_t>(n);
  }
  co_return out{done, std::move(l)};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::truncate(file& f, std::uint64_t size) {
  if (f.mount != mount_number_)
    co_return std::unexpected(error::invalid_argument);
  if (!f.writable)
    co_return std::unexpected(error::read_only);
  if (auto w = may_write(); !w)
    co_return w;
  if (f.is_dir())
    co_return std::unexpected(error::is_dir);
  if (size >= f.size) {
    if (size == f.size)
      co_return result<void>{};
    if (size > max_offset)
      co_return std::unexpected(error::too_large);
    const std::uint64_t need = clusters_for(size);
    if (need > l_.cluster_count)
      co_return std::unexpected(error::no_space);
    if (auto r = co_await grow(f, static_cast<std::uint32_t>(need), false); !r)
      co_return r;
    f.size = size;
    co_return co_await update_entry(f);
  }
  const file old = f;
  const auto keep = static_cast<std::uint32_t>(clusters_for(size));
  f.size = size;
  if (f.valid > size)
    f.valid = size;
  f.clusters = keep;
  if (keep == 0) {
    f.first_cluster = 0;
    f.contiguous = false;
  }
  f.cached_index = f.cached_cluster = 0;
  if (auto r = co_await update_entry(f); !r)
    co_return r;
  if (auto r = co_await sync(); !r) // the entry no longer reaches the tail
    co_return r;
  file tail = old;
  co_return co_await release_tail(tail, keep);
}

} // namespace vtr::exfat
