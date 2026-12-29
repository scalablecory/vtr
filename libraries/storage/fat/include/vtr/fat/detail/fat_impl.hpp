// The bodies of parse_boot_sector and of fat::volume's mount, unmount, sync, path and
// file operations (stat, open, mkdir, remove, next, read, truncate). Their declarations
// and contracts are in `../fat.hpp`, which includes this file at its end; included
// first, it includes fat.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/fat/fat.hpp> // IWYU pragma: keep

namespace vtr::fat {

constexpr result<layout> parse_boot_sector(std::span<const std::byte> s, std::uint32_t block_size,
                                           std::uint64_t device_blocks) noexcept {
  if (s.size() < 512)
    return std::unexpected(error::not_fat);
  const auto b = [&](std::size_t i) { return std::to_integer<std::uint8_t>(s[i]); };
  if (!((b(0) == 0xeb && b(2) == 0x90) || b(0) == 0xe9) || b(510) != 0x55 || b(511) != 0xaa)
    return std::unexpected(error::not_fat);
  layout l;
  l.sector_size = load_le16(s.data() + 11);
  l.sectors_per_cluster = b(13);
  l.reserved = load_le16(s.data() + 14);
  l.num_fats = b(16);
  l.root_entries = load_le16(s.data() + 17);
  const std::uint32_t tot16 = load_le16(s.data() + 19);
  l.media = b(21);
  const std::uint32_t fat16_size = load_le16(s.data() + 22);
  const std::uint32_t tot32 = load_le32(s.data() + 32);
  if (l.sector_size != 512 && l.sector_size != 1024 && l.sector_size != 2048 &&
      l.sector_size != 4096)
    return std::unexpected(error::not_fat);
  if (l.sectors_per_cluster == 0 || (l.sectors_per_cluster & (l.sectors_per_cluster - 1)))
    return std::unexpected(error::not_fat);
  l.cluster_bytes = l.sector_size * l.sectors_per_cluster;
  if (l.cluster_bytes > 65536 || l.reserved == 0 || l.num_fats == 0 || l.num_fats > 4 ||
      (l.media < 0xf8 && l.media != 0xf0))
    return std::unexpected(error::not_fat);
  if (l.sector_size != block_size)
    return std::unexpected(error::unsupported);
  l.total_sectors = tot16 ? tot16 : tot32;
  if (l.total_sectors == 0 || l.total_sectors > device_blocks)
    return std::unexpected(error::not_fat);
  l.fat_sectors = fat16_size ? fat16_size : load_le32(s.data() + 36);
  if (l.fat_sectors == 0)
    return std::unexpected(error::not_fat);
  l.root_sectors = (l.root_entries * 32 + l.sector_size - 1) / l.sector_size;
  l.root_start = std::uint64_t{l.reserved} + std::uint64_t{l.num_fats} * l.fat_sectors;
  l.data_start = l.root_start + l.root_sectors;
  if (l.data_start >= l.total_sectors)
    return std::unexpected(error::not_fat);
  const std::uint64_t clusters = (l.total_sectors - l.data_start) / l.sectors_per_cluster;
  if (clusters == 0 || clusters > 0x0ffffff5)
    return std::unexpected(error::not_fat);
  l.cluster_count = static_cast<std::uint32_t>(clusters);
  l.type = type_for(l.cluster_count);
  // The FAT must hold an entry per cluster (and the two reserved ones).
  const std::uint64_t fat_bytes = std::uint64_t{l.fat_sectors} * l.sector_size;
  const std::uint64_t need = l.type == fat_type::fat12   ? (std::uint64_t{clusters} + 2) * 3 / 2 + 1
                             : l.type == fat_type::fat16 ? (std::uint64_t{clusters} + 2) * 2
                                                         : (std::uint64_t{clusters} + 2) * 4;
  if (fat_bytes < need)
    return std::unexpected(error::not_fat);
  if (l.type == fat_type::fat32) {
    if (fat16_size != 0 || l.root_entries != 0 || tot16 != 0)
      return std::unexpected(error::not_fat);
    if (load_le16(s.data() + 42) != 0) // BPB_FSVer 0.0
      return std::unexpected(error::unsupported);
    const std::uint16_t ext = load_le16(s.data() + 40);
    l.mirrored = !(ext & 0x80);
    l.active_fat = static_cast<std::uint8_t>(ext & 0x0f);
    if (!l.mirrored && l.active_fat >= l.num_fats)
      return std::unexpected(error::not_fat);
    l.root_cluster = load_le32(s.data() + 44);
    if (!l.valid_cluster(l.root_cluster))
      return std::unexpected(error::not_fat);
    l.fsinfo_sector = load_le16(s.data() + 48);
    if (l.fsinfo_sector == 0 || l.fsinfo_sector >= l.reserved || l.fsinfo_sector == 0xffff)
      l.fsinfo_sector = 0;
    l.volume_id = load_le32(s.data() + 67);
    for (int i = 0; i < 11; ++i)
      l.label[i] = b(71 + i);
  } else {
    if (l.root_entries == 0 || (l.root_entries * 32) % l.sector_size)
      return std::unexpected(error::not_fat);
    l.volume_id = load_le32(s.data() + 39);
    for (int i = 0; i < 11; ++i)
      l.label[i] = b(43 + i);
  }
  return l;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::mount_with(D& dev, std::span<std::byte> cache,
                                                                mount_options o,
                                                                copy_reader by_copies) {
  if (dev_ != nullptr)
    co_return std::unexpected(error::invalid_argument);
  const io::block_geometry disk = dev.geometry();
  if (cache.size() < CacheSectors * disk.block_size ||
      reinterpret_cast<std::uintptr_t>(cache.data()) % disk.buffer_alignment)
    co_return std::unexpected(error::invalid_argument);
  dev_ = &dev;
  ++mount_number_; // what root() gave before is no handle of this mount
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
  closing_ = marked_dirty_ = false;
  fsinfo_dirty_ = set_dirty_flag_ = was_dirty_ = claims_set_ = false;
  flush_ = block::flush_state(disk.volatile_cache);
  new_count_ = 0;
  l_ = {};
  l_.sector_size = ss_; // for the first read
  l_.total_sectors = disk.block_count;
  ro_ = true; // nothing is written before the boot sector is checked
  needs_repair_ = met_copy_ = unproven_ = tells_copy_ = false;
  by_copies_ = by_copies;
  // FAT32's backup, when sector 0 cannot be read. One that can be read and is no FAT's is another
  // system's, whatever an old volume left behind it.
  auto boot = co_await sector(0, kind::boot, access::read);
  const bool backup =
      !boot && boot.error() == error::io && disk.block_count > detail::backup_boot_sector;
  if (backup)
    boot = co_await sector(detail::backup_boot_sector, kind::boot, access::read);
  if (!boot)
    co_return std::unexpected(boot.error());
  auto parsed = parse_boot_sector({*boot, ss_}, ss_, disk.block_count);
  if (backup) {
    if (!parsed || parsed->type != fat_type::fat32 ||
        parsed->reserved <= detail::backup_boot_sector ||
        load_le16(*boot + 50) != detail::backup_boot_sector)
      co_return std::unexpected(error::io); // what is wrong is that sector 0 cannot be read
    if (by_copies == nullptr)               // whose disk is it by now?
      co_return std::unexpected(error::reads_copy);
    parsed->from_backup = met_copy_ = true;
  }
  if (!parsed)
    co_return std::unexpected(parsed.error());
  l_ = *parsed;
  ro_ = o.read_only || disk.read_only;
  tells_copy_ = true; // until it takes writes
  if (o.date != 0)
    set_time(o.date, o.time);
  free_count_ = 0xffffffffu;
  counted_ = false;
  next_free_ = 2;
  if (l_.type == fat_type::fat32 && l_.fsinfo_sector != 0) {
    auto fi = co_await sector(l_.fsinfo_sector, kind::boot, access::read);
    const std::byte* p = fi ? *fi : nullptr;
    if (p == nullptr) {
      // A hint, which repair() makes anew. But after a read that failed nothing is written unasked.
      needs_repair_ = !ro_;
    } else if (load_le32(p) == detail::fsinfo_lead && load_le32(p + 484) == detail::fsinfo_struct &&
               load_le32(p + 508) == detail::fsinfo_trail) {
      const std::uint32_t free = load_le32(p + 488), next = load_le32(p + 492);
      if (free <= l_.cluster_count)
        free_count_ = free;
      if (l_.valid_cluster(next))
        next_free_ = next;
    } else {
      l_.fsinfo_sector = 0; // not a valid FSInfo: neither read nor written
    }
  }
  // The dirty flag: FAT[1]'s clean-shutdown bit (FAT16 0x8000, FAT32 0x08000000); FAT12
  // has none, so bit 0 of the boot sector's BS_Reserved1 (byte 37), where Windows NT and
  // Linux keep a dirty flag for every type.
  {
    // Without the first copy's mark it counts as dirty: a cut may have torn it as it was set.
    auto dirty = co_await dirty_flag();
    // With both lost, who saves files gets those that need nothing of it.
    if (!dirty && dirty.error() != error::reads_copy &&
        (by_copies == nullptr || dirty.error() != error::io))
      co_return std::unexpected(dirty.error());
    was_dirty_ = !dirty || *dirty || met_copy_;
  }
  // A power cut may have written FSInfo and lost FAT sectors (one sync group): its count
  // is not trusted on a dirty volume.
  if (was_dirty_)
    free_count_ = 0xffffffffu;
  needs_repair_ = needs_repair_ || (!ro_ && was_dirty_);
  // FAT32's root chain is allocated: a cluster of it the FAT calls free would go to the
  // next file, and mkdir zeroes what it takes (P12S-20).
  if (!ro_ && !needs_repair_ && l_.type == fat_type::fat32) {
    std::uint32_t c = l_.root_cluster;
    for (std::uint32_t steps = 0;; ++steps) {
      std::uint32_t n = 0;
      std::uint64_t m = 0;
      while (!fat_peek(c, n, m))
        if (auto r = co_await load(m, kind::fat); !r) {
          if (r.error() != error::reads_copy)
            co_return r;
          break; // `n` stays 0
        }
      if (l_.is_eoc(n))
        break;
      if (!l_.valid_cluster(n) || steps > l_.cluster_count) { // free, bad, a loop, not to be read
        needs_repair_ = true;
        break;
      }
      c = n;
    }
  }
  // The mark goes into the first FAT, then into the second. A cut in the first of these writes can
  // take that sector, so the other one has to be there: when an earlier cut took it, a repair
  // writes it first. Not this mount: after a read that failed it could be another card by now.
  if (!ro_ && !needs_repair_ && l_.type != fat_type::fat12 && l_.mirrored && l_.num_fats > 1) {
    const std::uint64_t lba = std::uint64_t{l_.reserved} + l_.fat_sectors;
    const auto second = co_await sector(lba, kind::boot, access::read);
    needs_repair_ = !second;
  }
  // The last step: a mount that fails before it leaves the volume clean. One that needs a repair
  // takes no writes until repair(), which marks it.
  if (!ro_ && !needs_repair_) {
    tells_copy_ = false;
    if (auto r = co_await set_dirty_flag(true); !r)
      co_return r;
    set_dirty_flag_ = marked_dirty_ = true;
  }
  unless_mounted.device = nullptr;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::unmount() {
  if (dev_ == nullptr)
    co_return std::unexpected(error::invalid_argument);
  if (!ro_) {
    if (auto r = co_await sync(); !r) // everything else first
      co_return r;
    closing_ = closing_ || set_dirty_flag_;
    if (set_dirty_flag_)
      if (auto r = co_await set_dirty_flag(false); !r)
        co_return r;
  }
  abandon(); // with nothing left to write
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::sync() {
  if (dev_ == nullptr)
    co_return std::unexpected(error::invalid_argument);
  if (ro_)
    co_return result<void>{};
  flush_.unanswered(std::span<cache_entry>(cache_));
  if (flush_.lost())
    co_return std::unexpected(error::writes_lost);
  ++stats_.syncs;
  // Every write asks for a flush, data evicted between syncs too: the first group's flush
  // also covers those, so nothing written earlier can land after the FAT that names it. The
  // second FAT waits until the first is safe: a cut that tears a sector of one leaves the other's.
  enum class pass : std::uint8_t { data, fats, copies, new_files, directories };
  for (const pass now :
       {pass::data, pass::fats, pass::copies, pass::new_files, pass::directories}) {
    if (now == pass::fats && fsinfo_dirty_ && l_.fsinfo_sector != 0) {
      if (auto r = co_await write_fsinfo(); !r)
        co_return r;
    }
    if (now == pass::new_files && !hide_new_sizes())
      continue; // the directories need one write only
    const kind k = now == pass::data ? kind::data : now <= pass::copies ? kind::fat : kind::dir;
    result<void> written{};
    for (std::size_t i = 0; i < CacheSectors && written; ++i) {
      const cache_entry& e = cache_[i];
      if (e.valid && e.dirty && group(e) == k)
        written = co_await write_back(i, now == pass::copies);
    }
    if (written && flush_.needed()) {
      ++stats_.flushes;
      auto request = dev_->flush(); // one whose frame is refused here was not asked for
      flush_.asked();
      const auto answer = co_await std::move(request);
      written = flush_answered(answer.has_value());
    }
    if (now == pass::new_files)
      show_new_sizes();
    if (!written)
      co_return written;
  }
  new_count_ = 0;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<entry_info>> volume<D, CacheSectors, Letters>::stat(std::string_view path) {
  file dir;
  entry_info entry;
  wanted what{.named = &entry};
  if (auto r = co_await locate(path, dir, what, entry); !r)
    co_return std::unexpected(r.error());
  if (what.name.empty())
    co_return std::unexpected(error::invalid_argument); // the root has no entry
  co_return entry;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<file>> volume<D, CacheSectors, Letters>::open(std::string_view path, open_mode m) {
  if (m.create || m.truncate)
    if (auto w = may_write(); !w)
      co_return std::unexpected(w.error());
  file dir;
  entry_record entry;
  wanted what;
  auto there = co_await locate(path, dir, what, entry);
  if (there && what.name.empty())
    co_return root();
  if (!there && there.error() == error::not_found && m.create && !what.name.empty())
    there = co_await create_entry(dir, what.name, attr::archive, 0, entry);
  else if (there && m.create && m.exclusive)
    there = std::unexpected(error::exists);
  if (!there)
    co_return std::unexpected(there.error());
  file f = to_file(entry);
  f.writable = m.write && (f.attributes & attr::read_only) == 0;
  if (m.truncate && !f.is_dir() && f.size != 0)
    if (auto r = co_await truncate(f, 0); !r)
      co_return std::unexpected(r.error());
  co_return f;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<file>> volume<D, CacheSectors, Letters>::open_existing(std::string_view path,
                                                                   bool write) {
  file dir;
  entry_record entry;
  wanted what;
  if (auto there = co_await locate(path, dir, what, entry); !there)
    co_return std::unexpected(there.error());
  if (what.name.empty())
    co_return root();
  file f = to_file(entry);
  f.writable = write && (f.attributes & attr::read_only) == 0;
  co_return f;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<file>> volume<D, CacheSectors, Letters>::mkdir(std::string_view path) {
  if (auto w = may_write(); !w)
    co_return std::unexpected(w.error());
  file dir;
  entry_record entry;
  wanted what;
  if (auto there = co_await locate(path, dir, what, entry); there)
    co_return std::unexpected(error::exists);
  else if (there.error() != error::not_found || what.name.empty()) // empty: no such directory
    co_return std::unexpected(there.error());
  // The new directory's cluster, zeroed, with "." and "..", before its entry exists.
  auto c = co_await allocate(0, true);
  if (!c)
    co_return std::unexpected(c.error());
  const std::uint32_t parent = dir.root ? 0 : dir.first_cluster;
  {
    auto s = co_await sector(l_.cluster_sector(*c), kind::dir, access::write);
    if (!s)
      co_return std::unexpected(s.error());
    write_short(*s, dot_name(1), attr::directory, *c, 0);
    write_short(*s + 32, dot_name(2), attr::directory, parent, 0);
  }
  auto e = co_await create_entry(dir, what.name, attr::directory, *c, entry, true);
  if (e)
    e = co_await finish_entry(entry);
  if (!e) {
    (void)co_await free_chain(*c);
    co_return std::unexpected(e.error());
  }
  co_return to_file(entry);
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::remove(std::string_view path) {
  if (auto w = may_write(); !w)
    co_return w;
  file dir;
  entry_record entry;
  wanted what;
  if (auto r = co_await locate(path, dir, what, entry); !r)
    co_return r;
  if (what.name.empty())
    co_return std::unexpected(error::invalid_argument);
  if (entry.is_dir()) {
    auto empty = co_await dir_is_empty(to_file(entry));
    if (!empty)
      co_return std::unexpected(empty.error());
    if (!*empty)
      co_return std::unexpected(error::not_empty);
  }
  if (auto r = co_await delete_entry(entry); !r)
    co_return r;
  if (entry.first_cluster != 0)
    if (auto r = co_await free_chain(entry.first_cluster); !r)
      co_return r;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::next(dir_cursor& c, entry_info& out) {
  if (dev_ == nullptr || c.mount != mount_number_)
    co_return std::unexpected(error::invalid_argument);
  if (c.of_file)
    co_return std::unexpected(error::not_dir);
  scan_state s(out);
  for (;;) {
    std::uint64_t m = 0;
    kind mk = kind::dir;
    switch (scan_step(c, s, m, mk)) {
    case step::miss:
      if (auto r = co_await load_or_pass(c, s, m, mk); !r)
        co_return std::unexpected(r.error());
      continue;
    case step::corrupt:
      co_return std::unexpected(error::corrupt);
    case step::ok:
      if (is_dot(s.e.sname))
        continue;
      put_name(s, out);
      out.may_be_deleted = c.may_be_deleted;
      co_return result<void>{};
    default:
      co_return std::unexpected(error::not_found);
    }
  }
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<std::pair<result<std::size_t>, vtr::lease>>
volume<D, CacheSectors, Letters>::read(file& f, std::uint64_t offset, vtr::lease l) {
  if (f.is_dir())
    co_return std::pair{result<std::size_t>(std::unexpected(error::is_dir)), std::move(l)};
  if (l.empty() || f.mount != mount_number_)
    co_return std::pair{result<std::size_t>(std::unexpected(error::invalid_argument)),
                        std::move(l)};
  if (offset >= f.size)
    co_return std::pair{result<std::size_t>(0), std::move(l)};
  std::uint64_t left = f.size - offset;
  if (left > l.tailroom())
    left = l.tailroom();
  std::size_t done = 0;
  while (done < left) {
    const std::uint64_t pos = offset + done;
    std::uint32_t c = 0;
    for (;;) {
      std::uint64_t m = 0;
      const step st =
          cluster_step(f, static_cast<std::uint32_t>(pos / l_.cluster_bytes), false, c, m);
      if (st == step::ok)
        break;
      if (st != step::miss)
        co_return std::pair{result<std::size_t>(std::unexpected(error::corrupt)), std::move(l)};
      if (auto r = co_await load(m, kind::fat); !r)
        co_return std::pair{result<std::size_t>(std::unexpected(r.error())), std::move(l)};
    }
    const std::uint32_t in_cluster = static_cast<std::uint32_t>(pos % l_.cluster_bytes);
    const std::uint64_t lba = l_.cluster_sector(c) + in_cluster / ss_;
    const std::uint32_t in_sector = in_cluster % ss_;
    std::size_t n = ss_ - in_sector;
    if (n > left - done)
      n = static_cast<std::size_t>(left - done);
    const std::byte* s = fast(lba, kind::data, access::read);
    if (s == nullptr) {
      const auto rest = l.spare().first(static_cast<std::size_t>(left - done));
      if (const std::uint32_t run = run_at(f, pos, lba, rest, block::direction::read)) {
        // Lent apart from `l`, which holds only what was read, also after a failure.
        n = std::size_t{run} * ss_;
        stats_.sector_reads += run;
        const bool filled =
            co_await block::transfer(*dev_, block::direction::read, lba, run, rest.first(n));
        if (!filled)
          co_return std::pair{result<std::size_t>(std::unexpected(error::io)), std::move(l)};
        (void)l.append(static_cast<std::uint32_t>(n));
        done += n;
        continue;
      }
      auto r = co_await sector(lba, kind::data, access::read);
      if (!r)
        co_return std::pair{result<std::size_t>(std::unexpected(r.error())), std::move(l)};
      s = *r;
    }
    std::memcpy(l.append(static_cast<std::uint32_t>(n)).data(), s + in_sector, n);
    done += n;
  }
  co_return std::pair{result<std::size_t>(done), std::move(l)};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::truncate(file& f, std::uint64_t size) {
  if (f.mount != mount_number_)
    co_return std::unexpected(error::invalid_argument);
  if (!f.writable)
    co_return std::unexpected(error::read_only);
  if (auto w = may_write(); !w)
    co_return w;
  if (f.is_dir())
    co_return std::unexpected(error::is_dir);
  if (size > 0xffffffffu)
    co_return std::unexpected(error::too_large);
  if (size >= f.size) {
    if (size == f.size)
      co_return result<void>{};
    auto r = co_await write_bytes(f, size, {}, true);
    if (!r)
      co_return std::unexpected(r.error());
    co_return result<void>{};
  }
  const std::uint32_t keep =
      static_cast<std::uint32_t>((size + l_.cluster_bytes - 1) / l_.cluster_bytes);
  std::uint32_t tail = 0; // first cluster to free
  std::uint32_t last = 0; // the new last cluster (keep > 0)
  if (keep == 0) {
    tail = f.first_cluster;
  } else {
    // A chain that loops back would free the clusters kept (P12S-21): walk it whole
    // first, which finds a loop (corrupt) before anything changes.
    if (auto n = co_await chain_length(f.first_cluster); !n)
      co_return std::unexpected(n.error());
    auto c = co_await cluster_at(f, keep - 1);
    if (!c)
      co_return std::unexpected(c.error());
    last = *c;
    auto n = co_await fat_get(last);
    if (!n)
      co_return std::unexpected(n.error());
    tail = l_.is_eoc(*n) || !l_.valid_cluster(*n) ? 0 : *n;
  }
  f.size = static_cast<std::uint32_t>(size);
  f.cached_index = f.cached_cluster = 0;
  for (;;) {
    if (auto r = co_await update_entry(f); !r)
      co_return r;
    if (f.first_cluster == 0)
      break; // not synced: an entry of size 0 has no claim on the cluster it still names
    if (auto r = co_await sync(); !r) // the entry no longer reaches the tail
      co_return r;
    if (keep != 0)
      break;
    f.first_cluster = 0; // after the size, or a torn write joins the size and another number
  }
  if (last != 0)
    if (auto r = co_await fat_put(last, l_.eoc()); !r)
      co_return r;
  if (tail != 0)
    if (auto r = co_await free_chain(tail); !r)
      co_return r;
  co_return result<void>{};
}

} // namespace vtr::fat
