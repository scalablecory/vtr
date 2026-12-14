// exFAT (Microsoft exFAT File System Specification, 2019), read and write, over any
// io::block_device (decision 0051).
//
// A volume<D, CacheSectors> mounts a block device (a whole disk or a partition through
// block::slice), checks the main boot region's checksum (the backup's when the main one
// fails), reads the allocation bitmap's and up-case table's entries from the root
// directory, loads the up-case table (decompressing it, its checksum checked) into the
// caller's room as the list of characters it changes, and keeps a fixed sector cache in
// caller memory. Path-based operations are coroutines: open (create, truncate,
// exclusive), read, write (extending; a gap from the valid data length is zero-filled),
// truncate (growing moves only the data length: the bytes past the valid data length read
// as zeros), remove (files and empty directories), rename (within or across directories),
// mkdir, stat, listing, sync and unmount. Names are UTF-8 in the API, UTF-16 on disk,
// compared through the volume's up-case table.
//
// Allocation: the bitmap says which clusters are in use; a file whose clusters are
// consecutive is kept without a FAT chain (NoFatChain), and becomes a chain (its FAT
// entries written) the first time it cannot grow in place. Entry sets this library writes
// never cross a sector boundary when they fit in one, so an update of a file's set is one
// sector write.
//
// Order of writes, and what power loss leaves (exFAT has no journal; README "Crash
// consistency"): dirty sectors are written in three groups, each followed by a device
// flush: file data and the sectors of clusters allocated since the last sync, then the
// allocation bitmap and the FAT, then directory sectors. A dirty bitmap, FAT or directory
// sector evicted from the cache makes a full sync. remove(), a shrinking truncate() and
// rename() make their directory change durable (a sync) before the clusters are freed or
// the old name deleted. A directory that grows gets a new copy of its entry set (durable
// before the old one is deleted), so a torn sector never loses the directory. While mounted for
// writing, VolumeDirty is set in the main boot sector (written and flushed at mount) and cleared by
// unmount().
//
// Ownership: the volume owns its cache memory and up-case room (the caller's spans, which
// must outlive it) and lends sectors to the device one request at a time, awaiting each;
// operations are not cancellable and must each run to completion before the volume is
// destroyed. A file handle is a plain value; two handles writing one file, a handle to a
// removed or renamed file, or a directory handle kept while the directory grows, are not
// supported (the README lists it). Operations on one volume must not run concurrently.
//
// Stack depth: as in fat, work on cached sectors is done by plain functions (fast(),
// fat_peek(), bit_peek(), cluster_step(), dir_step(), scan_step(), alloc_step()); a
// coroutine is awaited only to bring a sector in, which suspends on the device.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exfat/name.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::exfat {

enum class error : std::uint8_t {
  io = 1,      // the device failed a request
  not_exfat,   // no exFAT boot sector, a field out of range, or both boot checksums wrong
  unsupported, // a sector size other than the device's, a revision other than 1.x, an
               // up-case table with more mappings than the caller's room
  corrupt,     // a structure that cannot be right (a cluster out of range, a bad table)
  not_found,
  exists,
  not_dir,
  is_dir,
  not_empty,
  no_space, // no free cluster
  invalid_name,
  too_large, // an offset past 2^63
  read_only,
  invalid_argument, // a bad path or offset, a lease with no room, moving a directory into itself
  needs_repair,     // found dirty at mount: writes wait for repair() (check.hpp)
};
template <class T>
using result = std::expected<T, error>;

namespace attr {
inline constexpr std::uint16_t read_only = 0x01, hidden = 0x02, system = 0x04, directory = 0x10,
                               archive = 0x20;
}
// Entry types (6.2, 7).
namespace entry_type {
inline constexpr std::uint8_t end = 0x00, bitmap = 0x81, upcase = 0x82, label = 0x83, file = 0x85,
                              guid = 0xa0, stream = 0xc0, name = 0xc1;
inline constexpr std::uint8_t in_use = 0x80, secondary = 0x40, benign = 0x20; // 6.2.1
} // namespace entry_type
namespace volume_flag {
inline constexpr std::uint16_t active_fat = 1, dirty = 2, media_failure = 4;
}
inline constexpr std::uint32_t fat_eoc = 0xffffffffu, fat_bad = 0xfffffff7u;
inline constexpr std::size_t max_set_entries = 19;           // a file, a stream and 17 more
inline constexpr std::uint64_t max_dir_bytes = 256ull << 20; // 6.2.1: a directory's limit

// The geometry the main boot sector describes (3.1).
struct layout {
  std::uint32_t sector_size = 0, sector_shift = 0, sectors_per_cluster = 0, cluster_shift = 0,
                cluster_bytes = 0;
  std::uint64_t partition_offset = 0, volume_length = 0;
  std::uint32_t fat_offset = 0, fat_length = 0, heap_offset = 0, cluster_count = 0,
                root_cluster = 0, serial = 0;
  std::uint16_t revision = 0, flags = 0;
  std::uint8_t num_fats = 1, active_fat = 0, percent_in_use = 0xff;
  bool from_backup = false; // the main boot region's checksum failed: mounted from the backup

  [[nodiscard]] std::uint64_t cluster_sector(std::uint32_t c) const noexcept {
    return heap_offset + (std::uint64_t{c - 2} << (cluster_shift - sector_shift));
  }
  [[nodiscard]] bool valid_cluster(std::uint64_t c) const noexcept {
    return c >= 2 && c - 2 < cluster_count;
  }
  [[nodiscard]] std::uint64_t fat_sector(std::uint32_t n) const noexcept {
    return fat_offset + std::uint64_t{active_fat} * fat_length +
           (std::uint64_t{n} * 4 >> sector_shift);
  }
};

// Parses and checks a main or backup boot sector (3.1) for a device of `device_blocks`
// blocks of `block_size` bytes. Untrusted input: every field is range-checked. The
// region's checksum is checked by the caller (mount) over the eleven sectors.
constexpr result<layout> parse_boot_sector(std::span<const std::byte> s, std::uint32_t block_size,
                                           std::uint64_t device_blocks) noexcept {
  if (s.size() < 512)
    return std::unexpected(error::not_exfat);
  const auto b = [&](std::size_t i) { return std::to_integer<std::uint8_t>(s[i]); };
  constexpr char name[] = "EXFAT   ";
  if (b(0) != 0xeb || b(1) != 0x76 || b(2) != 0x90 || b(510) != 0x55 || b(511) != 0xaa)
    return std::unexpected(error::not_exfat);
  for (int i = 0; i < 8; ++i)
    if (b(3 + i) != static_cast<std::uint8_t>(name[i]))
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

// Where a 32-byte directory entry is.
struct slot_pos {
  std::uint64_t lba = 0;
  std::uint32_t offset = 0;
};

// A file or directory as found or listed: its file entry set.
struct entry_info {
  std::uint16_t attributes = 0;
  std::uint32_t first_cluster = 0;
  std::uint64_t size = 0;  // DataLength
  std::uint64_t valid = 0; // ValidDataLength
  bool contiguous = false; // NoFatChain
  bool hash_ok = true;     // NameHash matches the up-cased name (a hint; lookups compare names)
  std::uint32_t create_time = 0, modify_time = 0;
  std::array<char, max_name_bytes> name{}; // UTF-8
  std::size_t name_size = 0;
  std::array<slot_pos, max_set_entries> slots{}; // the set's entries, the file entry first
  std::uint8_t slot_count = 0;
  [[nodiscard]] std::string_view name_view() const noexcept { return {name.data(), name_size}; }
  [[nodiscard]] bool is_dir() const noexcept { return attributes & attr::directory; }
};

// A file or directory to read, write or list.
struct file {
  std::uint32_t first_cluster = 0;
  std::uint32_t clusters = 0; // allocated (at most the cluster count + 1: past it is corrupt)
  std::uint64_t size = 0, valid = 0;
  std::uint16_t attributes = 0;
  bool contiguous = false;
  bool root = false;    // the root directory (no entry set; size from its chain)
  bool system = false;  // the bitmap or the up-case table (no entry set)
  bool writable = true; // open_mode::write
  std::uint32_t create_time = 0;
  std::array<slot_pos, max_set_entries> slots{};
  std::uint8_t slot_count = 0;
  // The cluster at `cached_index` of a chain (0 if none yet): sequential access walks on.
  std::uint32_t cached_index = 0, cached_cluster = 0;
  [[nodiscard]] bool is_dir() const noexcept { return root || (attributes & attr::directory); }
};

struct dir_cursor {
  file dir;
  std::uint64_t index = 0; // the next entry's index in the directory
  bool done = false;
};

struct open_mode {
  bool create = false;    // create the file when it does not exist
  bool exclusive = false; // with create: fail with exists when it does
  bool truncate = false;  // cut an existing file to 0 bytes
  bool write = true;      // false: writes through this handle fail with read_only
};

// A timestamp (7.4.8): year - 1980 << 25 | month << 21 | day << 16 | hour << 11 |
// minute << 5 | second / 2.
constexpr std::uint32_t timestamp(unsigned year, unsigned month, unsigned day, unsigned hour = 0,
                                  unsigned minute = 0, unsigned second = 0) noexcept {
  return ((year - 1980) << 25) | (month << 21) | (day << 16) | (hour << 11) | (minute << 5) |
         (second / 2);
}

struct mount_options {
  bool read_only = false;
  // Written into entries (create and modify); the composition sets it from its clock with
  // set_time(). The default is 1980-01-01 00:00.
  std::uint32_t time = timestamp(1980, 1, 1);
};

struct volume_stats {
  std::uint64_t sector_reads = 0, sector_writes = 0, cache_hits = 0, evictions = 0,
                metadata_evictions = 0,        // evictions that forced a full sync
      syncs = 0, flushes = 0, conversions = 0; // contiguous files that became FAT chains
};

template <class V>
struct checker;

// CacheSectors: sectors the cache holds (at least 4: an entry set spans up to three
// sectors, all cached at once while it is updated); `cache` memory must be CacheSectors *
// sector size bytes, aligned to the device's buffer_alignment.
template <io::block_device D, std::size_t CacheSectors = 8>
class volume {
  static_assert(CacheSectors >= 4);
  template <class V>
  friend struct checker;
  enum class kind : std::uint8_t { data, alloc, dir, boot };
  enum class access : std::uint8_t { read, write, overwrite };
  struct cache_entry {
    std::uint64_t lba = 0;
    std::uint64_t age = 0;
    kind k = kind::data;
    bool valid = false, dirty = false, fresh = false;
  };
  // What a step over cached sectors ended with.
  enum class step : std::uint8_t { ok, end, miss, eoc, corrupt, no_space, taken, broken };
  using set_bytes = std::array<std::byte, max_set_entries * 32>;

public:
  volume() noexcept = default;
  volume(const volume&) = delete;
  volume& operator=(const volume&) = delete;

  [[nodiscard]] const layout& geometry() const noexcept { return l_; }
  [[nodiscard]] bool mounted() const noexcept { return dev_ != nullptr; }
  [[nodiscard]] bool read_only() const noexcept { return ro_; }
  // VolumeDirty was set when mounted: the volume was not unmounted cleanly.
  [[nodiscard]] bool was_dirty() const noexcept { return was_dirty_; }
  // Mounted for writing but found dirty: what a power cut may have left (two entry sets
  // naming one file, from a rename or a directory's growth) turns into a cluster freed
  // while in use at the next remove, so every write fails with needs_repair until
  // repair() (check.hpp) has run.
  [[nodiscard]] bool needs_repair() const noexcept { return needs_repair_; }
  [[nodiscard]] const volume_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const upcase_map& upcase() const noexcept { return up_; }
  // The volume label (UTF-8), empty if none.
  [[nodiscard]] std::string_view label() const noexcept { return {label_.data(), label_size_}; }
  void set_time(std::uint32_t t) noexcept { time_ = t; }
  D& device() const noexcept { return *dev_; }

  // --- mount and unmount -------------------------------------------------------------------
  // `upcase`: room for the up-case table's mappings (upcase_room entries is enough for the
  // recommended table); more mappings than room fails with unsupported.
  task<result<void>> mount(D& dev, std::span<std::byte> cache, std::span<std::uint32_t> upcase,
                           mount_options o = {}) {
    if (dev_ != nullptr)
      co_return std::unexpected(error::invalid_argument);
    const io::block_geometry g = dev.geometry();
    if (cache.size() < CacheSectors * g.block_size ||
        reinterpret_cast<std::uintptr_t>(cache.data()) % g.buffer_alignment)
      co_return std::unexpected(error::invalid_argument);
    dev_ = &dev;
    mem_ = cache;
    ss_ = g.block_size;
    for (auto& e : cache_)
      e = {};
    need_flush_ = set_dirty_flag_ = was_dirty_ = false;
    l_ = {};
    ro_ = true; // nothing is written before the volume is checked
    label_size_ = 0;
    // The main boot region, else the backup.
    result<layout> parsed = std::unexpected(error::not_exfat);
    for (std::uint64_t base : {std::uint64_t{0}, std::uint64_t{12}}) {
      parsed = co_await boot_region(base, g.block_count);
      if (parsed || parsed.error() != error::not_exfat)
        break;
    }
    if (!parsed)
      co_return fail_mount(parsed.error());
    l_ = *parsed;
    // The root directory's size is its chain's length.
    root_ = {};
    root_.root = true;
    root_.attributes = attr::directory;
    root_.first_cluster = l_.root_cluster;
    auto n = co_await chain_length(l_.root_cluster);
    if (!n)
      co_return fail_mount(n.error());
    if (std::uint64_t{*n} << l_.cluster_shift > max_dir_bytes)
      co_return fail_mount(error::corrupt);
    root_.clusters = *n;
    root_.size = root_.valid = std::uint64_t{*n} << l_.cluster_shift;
    if (auto r = co_await read_system_entries(); !r)
      co_return fail_mount(r.error());
    up_ = upcase_map(upcase);
    if (auto r = co_await load_upcase(); !r)
      co_return fail_mount(r.error());
    ro_ = o.read_only || g.read_only;
    time_ = o.time;
    next_free_ = 2;
    alloc_tried_ = 0;
    was_dirty_ = (l_.flags & volume_flag::dirty) != 0;
    if (!ro_ && !was_dirty_) {
      if (auto r = co_await write_flags(static_cast<std::uint16_t>(l_.flags | volume_flag::dirty));
          !r)
        co_return fail_mount(r.error());
      set_dirty_flag_ = true;
    }
    needs_repair_ = !ro_ && was_dirty_;
    // The clusters of the bitmap, the up-case table and the root are allocated: one the
    // bitmap calls free would go to the next file, and mkdir zeroes what it takes (P12S-20).
    if (!ro_ && !needs_repair_) {
      auto ok = co_await system_clusters_allocated();
      if (!ok)
        co_return fail_mount(ok.error());
      needs_repair_ = !*ok;
    }
    co_return result<void>{};
  }

  // Writes everything back (sync), clears VolumeDirty if its mount set it (a volume found
  // dirty stays dirty: it still needs a repair), and forgets the device. After an error
  // the volume stays mounted.
  task<result<void>> unmount() {
    if (dev_ == nullptr)
      co_return std::unexpected(error::invalid_argument);
    if (!ro_) {
      if (auto r = co_await sync(); !r)
        co_return r;
      if (set_dirty_flag_)
        if (auto r =
                co_await write_flags(static_cast<std::uint16_t>(l_.flags & ~volume_flag::dirty));
            !r)
          co_return r;
    }
    dev_ = nullptr;
    set_dirty_flag_ = needs_repair_ = false;
    co_return result<void>{};
  }

  // Writes every dirty sector in three groups, each followed by a device flush: data (and
  // fresh clusters), the bitmap and the FAT, directories.
  task<result<void>> sync() {
    if (ro_ || dev_ == nullptr)
      co_return result<void>{};
    ++stats_.syncs;
    for (kind k : {kind::data, kind::alloc, kind::dir}) {
      for (std::size_t i = 0; i < CacheSectors; ++i) {
        cache_entry& e = cache_[i];
        if (!e.valid || !e.dirty || group(e) != k)
          continue;
        if (auto r = co_await write_back(i); !r)
          co_return r;
      }
      if (need_flush_) {
        ++stats_.flushes;
        if (auto r = co_await dev_->flush(); !r)
          co_return std::unexpected(error::io);
        need_flush_ = false;
      }
    }
    co_return result<void>{};
  }

  // --- paths --------------------------------------------------------------------------------
  // The root directory as a file handle (for list()).
  [[nodiscard]] file root() const noexcept { return root_; }

  // The entry at `path` ("/a/b/c"; empty components skipped; "." and ".." fail with
  // invalid_name).
  task<result<entry_info>> stat(std::string_view path) {
    file dir;
    std::string_view leaf;
    if (auto r = co_await walk_to_parent(path, dir, leaf, 0); !r)
      co_return std::unexpected(r.error());
    if (leaf.empty())
      co_return std::unexpected(error::invalid_argument); // the root has no entry
    co_return co_await find(dir, leaf);
  }

  task<result<file>> open(std::string_view path, open_mode m = {}) {
    if (m.create || m.truncate)
      if (auto w = may_write(); !w)
        co_return std::unexpected(w.error());
    file dir, up;
    std::string_view leaf;
    if (auto r = co_await walk_to_parent(path, dir, leaf, 0, &up); !r)
      co_return std::unexpected(r.error());
    if (leaf.empty())
      co_return root();
    auto e = co_await find(dir, leaf);
    if (!e && e.error() == error::not_found && m.create) {
      new_entry ne;
      ne.attributes = attr::archive;
      e = co_await create_entry(dir, &up, leaf, ne);
      if (!e)
        co_return std::unexpected(e.error());
    } else if (!e) {
      co_return std::unexpected(e.error());
    } else if (m.create && m.exclusive) {
      co_return std::unexpected(error::exists);
    }
    file f = to_file(*e);
    f.writable = m.write;
    if (m.truncate && !f.is_dir() && f.size != 0)
      if (auto r = co_await truncate(f, 0); !r)
        co_return std::unexpected(r.error());
    co_return f;
  }

  task<result<file>> mkdir(std::string_view path) {
    if (auto w = may_write(); !w)
      co_return std::unexpected(w.error());
    file dir, up;
    std::string_view leaf;
    if (auto r = co_await walk_to_parent(path, dir, leaf, 0, &up); !r)
      co_return std::unexpected(r.error());
    if (leaf.empty())
      co_return std::unexpected(error::exists);
    if (auto e = co_await find(dir, leaf); e)
      co_return std::unexpected(error::exists);
    else if (e.error() != error::not_found)
      co_return std::unexpected(e.error());
    // The new directory's cluster, zeroed (no entries: exFAT has no "." or ".."), before
    // its entry exists.
    file d;
    d.attributes = attr::directory;
    if (auto r = co_await extend(d, 1, true); !r)
      co_return std::unexpected(r.error());
    new_entry ne;
    ne.attributes = attr::directory;
    ne.first_cluster = d.first_cluster;
    ne.size = ne.valid = l_.cluster_bytes;
    ne.contiguous = true;
    auto e = co_await create_entry(dir, &up, leaf, ne);
    if (!e) {
      (void)co_await release_tail(d, 0);
      co_return std::unexpected(e.error());
    }
    co_return to_file(*e);
  }

  // Removes a file or an empty directory. The entry set's removal is made durable (a sync)
  // before its clusters are freed.
  task<result<void>> remove(std::string_view path) {
    if (auto w = may_write(); !w)
      co_return w;
    file dir;
    std::string_view leaf;
    if (auto r = co_await walk_to_parent(path, dir, leaf, 0); !r)
      co_return std::unexpected(r.error());
    if (leaf.empty())
      co_return std::unexpected(error::invalid_argument);
    auto e = co_await find(dir, leaf);
    if (!e)
      co_return std::unexpected(e.error());
    file f = to_file(*e);
    if (e->is_dir()) {
      auto empty = co_await dir_is_empty(f);
      if (!empty)
        co_return std::unexpected(empty.error());
      if (!*empty)
        co_return std::unexpected(error::not_empty);
    }
    if (auto r = co_await delete_set(*e); !r)
      co_return r;
    if (auto r = co_await sync(); !r)
      co_return r;
    co_return co_await release_tail(f, 0);
  }

  // Gives `from` the name `to` (in the same directory or another; `to` must not exist,
  // except as `from` itself under another case). The new entry set is made durable (a
  // sync) before the old one is deleted, and the deletion is synced too: a power cut
  // during the call leaves one name or both, never neither; a rename that returned is
  // durable.
  task<result<void>> rename(std::string_view from, std::string_view to) {
    if (auto w = may_write(); !w)
      co_return w;
    file fdir;
    std::string_view fleaf;
    if (auto r = co_await walk_to_parent(from, fdir, fleaf, 0); !r)
      co_return std::unexpected(r.error());
    if (fleaf.empty())
      co_return std::unexpected(error::invalid_argument);
    auto e = co_await find(fdir, fleaf);
    if (!e)
      co_return std::unexpected(e.error());
    file tdir, up;
    std::string_view tleaf;
    // A directory cannot move into itself or below it.
    if (auto r = co_await walk_to_parent(to, tdir, tleaf, e->is_dir() ? e->first_cluster : 0, &up);
        !r)
      co_return std::unexpected(r.error());
    if (tleaf.empty())
      co_return std::unexpected(error::invalid_argument);
    if (auto t = co_await find(tdir, tleaf); t) {
      if (t->slots[0].lba != e->slots[0].lba || t->slots[0].offset != e->slots[0].offset)
        co_return std::unexpected(error::exists);
    } else if (t.error() != error::not_found) {
      co_return std::unexpected(t.error());
    }
    new_entry ne;
    ne.attributes = e->attributes;
    ne.first_cluster = e->first_cluster;
    ne.size = e->size;
    ne.valid = e->valid;
    ne.contiguous = e->contiguous;
    ne.create_time = e->create_time;
    ne.modify_time = e->modify_time;
    ne.keep_times = true;
    auto made = co_await create_entry(tdir, &up, tleaf, ne);
    if (!made)
      co_return std::unexpected(made.error());
    if (auto r = co_await sync(); !r)
      co_return r;
    if (auto r = co_await delete_set(*e); !r)
      co_return r;
    co_return co_await sync(); // durable when it returns: the window with both names ends
  }

  // --- directories -----------------------------------------------------------------------------
  // A handle for an entry next() listed (read-write unless the volume is not).
  [[nodiscard]] file handle(const entry_info& e) const noexcept { return to_file(e); }
  [[nodiscard]] dir_cursor list(const file& dir) const noexcept {
    dir_cursor c;
    c.dir = dir;
    c.dir.cached_index = c.dir.cached_cluster = 0;
    return c;
  }
  // The next file or directory (entry sets whose checksum or structure is wrong, and the
  // root's bitmap, up-case and label entries, skipped), or not_found at the end.
  task<result<entry_info>> next(dir_cursor& c) {
    if (!c.dir.is_dir())
      co_return std::unexpected(error::not_dir);
    scan_state s;
    for (;;) {
      std::uint64_t m = 0;
      kind mk = kind::dir;
      switch (scan_step(c, s, m, mk)) {
      case step::miss:
        if (auto r = co_await load(m, mk); !r)
          co_return std::unexpected(r.error());
        continue;
      case step::corrupt:
        co_return std::unexpected(error::corrupt);
      case step::ok:
        co_return s.e;
      default:
        co_return std::unexpected(error::not_found);
      }
    }
  }

  // --- files -------------------------------------------------------------------------------------
  // Appends up to lease.tailroom() bytes of `f` from `offset` to the lease; the count (0
  // at or past the end). Bytes past the valid data length read as zeros.
  task<std::pair<result<std::size_t>, vtr::lease>> read(file& f, std::uint64_t offset,
                                                        vtr::lease l) {
    using out = std::pair<result<std::size_t>, vtr::lease>;
    if (f.is_dir())
      co_return out{std::unexpected(error::is_dir), std::move(l)};
    if (l.empty())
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
      std::uint64_t n = ss_ - in_sector;
      if (n > left - done)
        n = left - done;
      if (n > valid - pos)
        n = valid - pos;
      const std::byte* s = fast(lba, kind::data, access::read);
      if (s == nullptr) {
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

  // Writes the lease's active region at `offset`, extending the file (a gap from the valid
  // data length is zero-filled). All clusters are allocated before any byte is written:
  // with no space, nothing changes. The lease comes back.
  task<std::pair<result<std::size_t>, vtr::lease>> write(file& f, std::uint64_t offset,
                                                         vtr::lease l) {
    auto r = co_await write_bytes(f, offset, l.bytes());
    co_return std::pair{std::move(r), std::move(l)};
  }

  // Sets the size. Shrinking makes the new size durable (a sync) before the clusters past
  // it are freed; growing allocates clusters and moves the data length only (the new
  // bytes, past the valid data length, read as zeros).
  task<result<void>> truncate(file& f, std::uint64_t size) {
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

private:
  static constexpr std::uint64_t max_offset = std::uint64_t{1} << 62;
  std::byte* memory(std::size_t i) const noexcept { return mem_.data() + i * ss_; }
  static kind group(const cache_entry& e) noexcept { return e.fresh ? kind::data : e.k; }
  std::uint64_t clusters_for(std::uint64_t bytes) const noexcept {
    return (bytes + l_.cluster_bytes - 1) >> l_.cluster_shift;
  }
  // Saturated: an index past 2^32 - 1 (a hostile length, P12S-22) stays past every chain,
  // so cluster_step refuses it rather than wrapping to a low cluster.
  std::uint32_t cluster_index(std::uint64_t pos) const noexcept {
    const std::uint64_t i = pos >> l_.cluster_shift;
    return i > 0xffffffffu ? 0xffffffffu : static_cast<std::uint32_t>(i);
  }

  // --- the sector cache
  // ------------------------------------------------------------------------------
  // The cached sector `lba`, without I/O: a hit (marked dirty for write and overwrite, and
  // zeroed for overwrite), or for overwrite a free or clean slot taken; else nullptr.
  std::byte* fast(std::uint64_t lba, kind k, access a) noexcept {
    ++clock_;
    for (std::size_t i = 0; i < CacheSectors; ++i) {
      cache_entry& e = cache_[i];
      if (e.valid && e.lba == lba) {
        ++stats_.cache_hits;
        e.age = clock_;
        if (a != access::read) {
          e.dirty = true;
          if (k != kind::data)
            e.k = k;
        }
        if (a == access::overwrite) {
          std::memset(memory(i), 0, ss_);
          e.fresh = true;
        }
        return memory(i);
      }
    }
    if (a != access::overwrite)
      return nullptr;
    std::size_t best = CacheSectors;
    for (std::size_t i = 0; i < CacheSectors; ++i) {
      const cache_entry& e = cache_[i];
      if (!e.valid) {
        best = i;
        break;
      }
      if (!e.dirty && (best == CacheSectors || e.age < cache_[best].age))
        best = i;
    }
    if (best == CacheSectors)
      return nullptr;
    if (cache_[best].valid)
      ++stats_.evictions;
    std::memset(memory(best), 0, ss_);
    cache_[best] = {lba, clock_, k, true, true, true};
    return memory(best);
  }

  task<result<void>> write_back(std::size_t i) {
    cache_entry& e = cache_[i];
    vtr::lease w = vtr::lease::borrow({memory(i), ss_});
    w.commit(ss_);
    need_flush_ = true;
    auto r = co_await dev_->write_blocks(e.lba, std::move(w));
    ++stats_.sector_writes;
    if (!r.status)
      co_return std::unexpected(error::io);
    e.dirty = false;
    e.fresh = false;
    co_return result<void>{};
  }

  // The cache slot for `lba`, read from the device unless `a` is overwrite (zero-filled
  // then); marked dirty for write and overwrite.
  task<result<std::byte*>> sector(std::uint64_t lba, kind k, access a) {
    if (dev_ == nullptr)
      co_return std::unexpected(error::invalid_argument);
    if (a != access::read && ro_)
      co_return std::unexpected(error::read_only);
    if (lba >= l_.volume_length && l_.volume_length != 0)
      co_return std::unexpected(error::corrupt);
    if (std::byte* p = fast(lba, k, a))
      co_return p;
    auto slot = co_await victim();
    if (!slot)
      co_return std::unexpected(slot.error());
    cache_entry& e = cache_[*slot];
    e.valid = false;
    if (a == access::overwrite) {
      std::memset(memory(*slot), 0, ss_);
    } else {
      vtr::lease r = vtr::lease::borrow({memory(*slot), ss_});
      auto c = co_await dev_->read_blocks(lba, 1, std::move(r));
      ++stats_.sector_reads;
      if (!c.status)
        co_return std::unexpected(error::io);
    }
    e = {lba, ++clock_, k, true, a != access::read, a == access::overwrite};
    co_return memory(*slot);
  }
  // Brings `lba` into the cache (only called when it is not there: it suspends on I/O).
  task<result<void>> load(std::uint64_t lba, kind k) {
    auto s = co_await sector(lba, k, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    co_return result<void>{};
  }

  // A slot to reuse: an empty one, the least recently used clean one, the least recently
  // used dirty data one (written back), else everything is synced first.
  task<result<std::size_t>> victim() {
    std::size_t best = CacheSectors;
    for (int pass = 0; pass < 2; ++pass) {
      for (std::size_t i = 0; i < CacheSectors; ++i) {
        const cache_entry& e = cache_[i];
        if (!e.valid)
          co_return i;
        const bool ok = pass == 0 ? !e.dirty : group(e) == kind::data;
        if (ok && (best == CacheSectors || e.age < cache_[best].age))
          best = i;
      }
      if (best != CacheSectors)
        break;
    }
    ++stats_.evictions;
    if (best != CacheSectors) {
      if (cache_[best].dirty)
        if (auto r = co_await write_back(best); !r)
          co_return std::unexpected(r.error());
      co_return best;
    }
    ++stats_.metadata_evictions;
    if (auto r = co_await sync(); !r)
      co_return std::unexpected(r.error());
    best = 0;
    for (std::size_t i = 1; i < CacheSectors; ++i)
      if (cache_[i].age < cache_[best].age)
        best = i;
    co_return best;
  }

  result<void> fail_mount(error e) noexcept {
    dev_ = nullptr;
    return std::unexpected(e);
  }
  // Whether a write may change the volume now.
  [[nodiscard]] result<void> may_write() const noexcept {
    if (ro_)
      return std::unexpected(error::read_only);
    if (needs_repair_)
      return std::unexpected(error::needs_repair);
    return {};
  }
  // repair() finished: writes are safe, and unmount() may call the volume clean.
  void repaired() noexcept {
    needs_repair_ = false;
    set_dirty_flag_ = true;
  }

  // --- the boot region ---------------------------------------------------------------------
  // The boot sector at `base` (0: main, 12: backup), parsed, its region's checksum checked.
  task<result<layout>> boot_region(std::uint64_t base, std::uint64_t blocks) {
    if (blocks < base + 12)
      co_return std::unexpected(error::not_exfat);
    auto s = co_await sector(base, kind::boot, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    auto parsed = parse_boot_sector({*s, ss_}, ss_, blocks);
    if (!parsed)
      co_return parsed;
    std::uint32_t sum = 0;
    for (std::uint32_t i = 0; i < 12; ++i) {
      const std::byte* p = fast(base + i, kind::boot, access::read);
      if (p == nullptr) {
        auto r = co_await sector(base + i, kind::boot, access::read);
        if (!r)
          co_return std::unexpected(r.error());
        p = *r;
      }
      if (i < 11) {
        sum = boot_checksum(sum, {p, ss_}, i);
        continue;
      }
      for (std::uint32_t k = 0; k < ss_; k += 4)
        if (load_le32(p + k) != sum)
          co_return std::unexpected(error::not_exfat);
    }
    parsed->from_backup = base != 0;
    co_return parsed;
  }

  // Sets VolumeFlags in the main boot sector (outside the checksum) and makes it durable.
  task<result<void>> write_flags(std::uint16_t flags) {
    if (l_.from_backup) { // the main region is damaged: do not write into it
      l_.flags = flags;
      co_return result<void>{};
    }
    auto s = co_await sector(0, kind::boot, access::write);
    if (!s)
      co_return std::unexpected(s.error());
    store_le16(*s + 106, flags);
    l_.flags = flags;
    for (std::size_t i = 0; i < CacheSectors; ++i)
      if (cache_[i].valid && cache_[i].lba == 0 && cache_[i].dirty)
        if (auto r = co_await write_back(i); !r)
          co_return r;
    ++stats_.flushes;
    if (auto r = co_await dev_->flush(); !r)
      co_return std::unexpected(error::io);
    need_flush_ = false;
    co_return result<void>{};
  }

  // The bitmap, up-case and label entries of the root directory (7.1 to 7.3).
  task<result<void>> read_system_entries() {
    bm_ = {};
    upf_ = {};
    std::uint32_t up_sum = 0;
    bool have_bm = false, have_up = false;
    dir_cursor c = list(root_);
    for (;;) {
      slot_pos p;
      std::uint64_t m = 0;
      const step st = dir_step(c, p, m);
      if (st == step::miss) {
        if (auto r = co_await load(m, kind::alloc); !r)
          co_return r;
        continue;
      }
      if (st == step::corrupt)
        co_return std::unexpected(error::corrupt);
      if (st != step::ok)
        break;
      const std::byte* s = fast(p.lba, kind::dir, access::read);
      if (s == nullptr) {
        auto r = co_await sector(p.lba, kind::dir, access::read);
        if (!r)
          co_return std::unexpected(r.error());
        s = *r;
      }
      const std::byte* d = s + p.offset;
      const auto type = std::to_integer<std::uint8_t>(d[0]);
      if (type == entry_type::end)
        break;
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
      if (!contiguous)
        co_return std::unexpected(contiguous.error());
      f->contiguous = *contiguous;
    }
    up_sum_ = up_sum;
    co_return result<void>{};
  }

  // The up-case table, decompressed into up_, its checksum checked.
  task<result<void>> load_upcase() {
    upcase_reader rd;
    rd.map = &up_;
    for (std::uint64_t pos = 0; pos < upf_.size;) {
      std::uint32_t c = 0;
      for (;;) {
        std::uint64_t m = 0;
        const step st = cluster_step(upf_, cluster_index(pos), c, m);
        if (st == step::ok)
          break;
        if (st != step::miss)
          co_return std::unexpected(error::corrupt);
        if (auto r = co_await load(m, kind::alloc); !r)
          co_return r;
      }
      const std::uint64_t lba =
          l_.cluster_sector(c) + ((pos & (l_.cluster_bytes - 1)) >> l_.sector_shift);
      auto s = co_await sector(lba, kind::data, access::read);
      if (!s)
        co_return std::unexpected(s.error());
      const std::uint64_t n = upf_.size - pos < ss_ ? upf_.size - pos : ss_;
      rd.feed({*s, static_cast<std::size_t>(n)});
      if (rd.too_long)
        co_return std::unexpected(error::corrupt);
      pos += n;
    }
    if (rd.checksum != up_sum_)
      co_return std::unexpected(error::corrupt);
    if (rd.overflow)
      co_return std::unexpected(error::unsupported);
    co_return result<void>{};
  }

  // --- the FAT and the bitmap ----------------------------------------------------------------
  // Entry `n` (< cluster_count + 2) from the cache; false with `miss` the sector to load.
  bool fat_peek(std::uint32_t n, std::uint32_t& v, std::uint64_t& miss) noexcept {
    const std::uint64_t lba = l_.fat_sector(n);
    const std::byte* s = fast(lba, kind::alloc, access::read);
    if (s == nullptr) {
      miss = lba;
      return false;
    }
    v = load_le32(s + ((std::size_t{n} * 4) & (ss_ - 1)));
    return true;
  }
  bool fat_poke(std::uint32_t n, std::uint32_t v, std::uint64_t& miss) noexcept {
    const std::uint64_t lba = l_.fat_sector(n);
    std::byte* s = fast(lba, kind::alloc, access::write);
    if (s == nullptr) {
      miss = lba;
      return false;
    }
    store_le32(s + ((std::size_t{n} * 4) & (ss_ - 1)), v);
    return true;
  }
  task<result<void>> fat_put(std::uint32_t n, std::uint32_t v) {
    for (;;) {
      std::uint64_t m = 0;
      if (fat_poke(n, v, m))
        co_return result<void>{};
      if (auto r = co_await load(m, kind::alloc); !r)
        co_return r;
    }
  }

  // The bitmap byte holding cluster `c`'s bit: its sector (from the cache) and offset.
  step bit_locate(std::uint32_t c, std::uint64_t& lba, std::uint32_t& off,
                  std::uint64_t& miss) noexcept {
    const std::uint64_t byte = (c - 2) / 8;
    std::uint32_t bc = 0;
    if (const step st = cluster_step(bm_, cluster_index(byte), bc, miss); st != step::ok)
      return st;
    const std::uint64_t in = byte & (l_.cluster_bytes - 1);
    lba = l_.cluster_sector(bc) + (in >> l_.sector_shift);
    off = static_cast<std::uint32_t>(in & (ss_ - 1));
    return step::ok;
  }
  // Cluster `c`'s bit: ok with `used` set, miss, or corrupt.
  step bit_peek(std::uint32_t c, bool& used, std::uint64_t& miss) noexcept {
    std::uint64_t lba = 0;
    std::uint32_t off = 0;
    if (const step st = bit_locate(c, lba, off, miss); st != step::ok)
      return st;
    const std::byte* s = fast(lba, kind::alloc, access::read);
    if (s == nullptr) {
      miss = lba;
      return step::miss;
    }
    used = (std::to_integer<std::uint8_t>(s[off]) >> ((c - 2) % 8)) & 1;
    return step::ok;
  }
  step bit_poke(std::uint32_t c, bool used, std::uint64_t& miss) noexcept {
    std::uint64_t lba = 0;
    std::uint32_t off = 0;
    if (const step st = bit_locate(c, lba, off, miss); st != step::ok)
      return st;
    std::byte* s = fast(lba, kind::alloc, access::write);
    if (s == nullptr) {
      miss = lba;
      return step::miss;
    }
    const auto bit = std::byte{static_cast<std::uint8_t>(1u << ((c - 2) % 8))};
    s[off] = used ? (s[off] | bit) : (s[off] & ~bit);
    return step::ok;
  }
  task<result<void>> bit_put(std::uint32_t c, bool used) {
    for (;;) {
      std::uint64_t m = 0;
      const step st = bit_poke(c, used, m);
      if (st == step::ok)
        co_return result<void>{};
      if (st != step::miss)
        co_return std::unexpected(error::corrupt);
      if (auto r = co_await load(m, kind::alloc); !r)
        co_return r;
    }
  }

  // Whether every cluster of the bitmap, the up-case table and the root directory has its
  // bit set.
  task<result<bool>> system_clusters_allocated() {
    for (file f : {bm_, upf_, root_}) {
      for (std::uint32_t i = 0; i < f.clusters; ++i) {
        std::uint32_t c = 0;
        bool used = false;
        for (step st = step::miss; st != step::ok;) {
          std::uint64_t m = 0;
          st = cluster_step(f, i, c, m);
          if (st == step::ok)
            st = bit_peek(c, used, m);
          if (st == step::corrupt)
            co_return std::unexpected(error::corrupt);
          if (st == step::miss)
            if (auto r = co_await load(m, kind::alloc); !r)
              co_return std::unexpected(r.error());
        }
        if (!used)
          co_return false;
      }
    }
    co_return true;
  }

  // Takes cluster `c` if it is free: ok, taken (in use), miss, corrupt.
  step take_step(std::uint32_t c, std::uint64_t& miss) noexcept {
    bool used = false;
    if (const step st = bit_peek(c, used, miss); st != step::ok)
      return st;
    if (used)
      return step::taken;
    return bit_poke(c, true, miss);
  }
  // One allocation from the cache: the next free cluster from the hint, marked in use. A
  // miss keeps the scan's progress (next_free_, alloc_tried_) for the retry.
  step alloc_step(std::uint32_t& out, std::uint64_t& miss) noexcept {
    std::uint32_t c = next_free_;
    for (; alloc_tried_ < l_.cluster_count; ++alloc_tried_, ++c) {
      if (!l_.valid_cluster(c))
        c = 2;
      const step st = take_step(c, miss);
      if (st == step::taken)
        continue;
      if (st != step::ok) {
        next_free_ = c;
        return st;
      }
      next_free_ = c + 1;
      alloc_tried_ = 0;
      out = c;
      return step::ok;
    }
    alloc_tried_ = 0;
    return step::no_space;
  }

  // Grows `f` to `need` clusters: the next consecutive cluster when it is free (the file
  // stays without a chain), else any free one (a contiguous file becomes a FAT chain).
  // New clusters are zeroed when asked (their sectors then go out with the data, before
  // the bitmap names them). On failure the clusters this call took are given back.
  task<result<void>> grow(file& f, std::uint32_t need, bool zero) {
    const file before = f;
    auto r = co_await extend(f, need, zero);
    if (!r) {
      const error e = r.error();
      (void)co_await release_tail(f, before.clusters);
      f.first_cluster = before.first_cluster;
      f.contiguous = before.contiguous;
      f.cached_index = f.cached_cluster = 0;
      co_return std::unexpected(e);
    }
    co_return result<void>{};
  }
  task<result<void>> extend(file& f, std::uint32_t need, bool zero) {
    while (f.clusters < need) {
      std::uint32_t c = 0;
      if (f.clusters > 0 && f.contiguous) {
        const std::uint64_t next = std::uint64_t{f.first_cluster} + f.clusters;
        if (l_.valid_cluster(next)) {
          for (;;) {
            std::uint64_t m = 0;
            const step st = take_step(static_cast<std::uint32_t>(next), m);
            if (st == step::ok)
              c = static_cast<std::uint32_t>(next);
            if (st != step::miss)
              break;
            if (auto r = co_await load(m, kind::alloc); !r)
              co_return r;
          }
        }
      }
      if (c == 0) {
        for (;;) {
          std::uint64_t m = 0;
          const step st = alloc_step(c, m);
          if (st == step::ok)
            break;
          if (st == step::no_space)
            co_return std::unexpected(error::no_space);
          if (st != step::miss) {
            alloc_tried_ = 0;
            co_return std::unexpected(error::corrupt);
          }
          if (auto r = co_await load(m, kind::alloc); !r) {
            alloc_tried_ = 0;
            co_return r;
          }
        }
      }
      if (auto r = co_await attach(f, c); !r) {
        (void)co_await bit_put(c, false); // not the file's yet: give it back
        co_return r;
      }
      if (zero)
        for (std::uint32_t i = 0; i < l_.sectors_per_cluster; ++i)
          if (fast(l_.cluster_sector(c) + i, kind::data, access::overwrite) == nullptr)
            if (auto s = co_await sector(l_.cluster_sector(c) + i, kind::data, access::overwrite);
                !s)
              co_return std::unexpected(s.error());
    }
    co_return result<void>{};
  }

  // Links the taken cluster `c` after `f`'s last and counts it.
  task<result<void>> attach(file& f, std::uint32_t c) {
    if (f.clusters == 0) {
      f.first_cluster = c;
      f.contiguous = true;
    } else if (f.contiguous && c != f.first_cluster + f.clusters) {
      // Not consecutive: the file becomes a chain. Its FAT entries are written now (they go
      // out with the bitmap, before the entry set drops NoFatChain).
      ++stats_.conversions;
      for (std::uint32_t i = 0; i < f.clusters; ++i)
        if (auto r = co_await fat_put(f.first_cluster + i,
                                      i + 1 < f.clusters ? f.first_cluster + i + 1 : c);
            !r)
          co_return r;
      if (auto r = co_await fat_put(c, fat_eoc); !r)
        co_return r;
      f.contiguous = false;
      f.cached_index = f.cached_cluster = 0;
    } else if (!f.contiguous) {
      std::uint32_t last = 0;
      for (;;) {
        std::uint64_t m = 0;
        const step st = cluster_step(f, f.clusters - 1, last, m);
        if (st == step::ok)
          break;
        if (st != step::miss)
          co_return std::unexpected(error::corrupt);
        if (auto r = co_await load(m, kind::alloc); !r)
          co_return r;
      }
      if (auto r = co_await fat_put(c, fat_eoc); !r)
        co_return r;
      if (auto r = co_await fat_put(last, c); !r)
        co_return r;
    }
    ++f.clusters;
    co_return result<void>{};
  }

  // Frees `f`'s clusters from chain index `keep` on (a chain is ended at keep - 1), and
  // leaves `f` with `keep` clusters.
  task<result<void>> release_tail(file& f, std::uint32_t keep) {
    if (f.first_cluster == 0 || keep >= f.clusters) {
      if (keep < f.clusters)
        f.clusters = keep;
      co_return result<void>{};
    }
    std::uint32_t prev = 0;
    for (std::uint32_t i = keep == 0 ? 0 : keep - 1; i < f.clusters; ++i) {
      std::uint32_t c = 0;
      for (;;) {
        std::uint64_t m = 0;
        const step st = cluster_step(f, i, c, m);
        if (st == step::ok)
          break;
        if (st != step::miss)
          co_return std::unexpected(error::corrupt);
        if (auto r = co_await load(m, kind::alloc); !r)
          co_return r;
      }
      if (i + 1 == keep) {
        prev = c;
        continue;
      }
      if (auto r = co_await bit_put(c, false); !r)
        co_return r;
    }
    if (!f.contiguous && prev != 0)
      if (auto r = co_await fat_put(prev, fat_eoc); !r)
        co_return r;
    f.clusters = keep;
    if (keep == 0) {
      f.first_cluster = 0;
      f.contiguous = false;
    }
    f.cached_index = f.cached_cluster = 0;
    co_return result<void>{};
  }

  // The cluster at chain index `index` (< f.clusters) of `f`: arithmetic for a contiguous
  // file, else walking the FAT from its cached position. Progress is kept in f across
  // misses.
  step cluster_step(file& f, std::uint32_t index, std::uint32_t& out,
                    std::uint64_t& miss) noexcept {
    if (index >= f.clusters || f.first_cluster == 0)
      return step::corrupt;
    if (f.contiguous) {
      const std::uint64_t c = std::uint64_t{f.first_cluster} + index;
      if (!l_.valid_cluster(c))
        return step::corrupt;
      out = static_cast<std::uint32_t>(c);
      return step::ok;
    }
    if (f.cached_cluster == 0 || f.cached_index > index) {
      f.cached_index = 0;
      f.cached_cluster = f.first_cluster;
    }
    while (f.cached_index < index) {
      const std::uint32_t c = f.cached_cluster;
      if (!l_.valid_cluster(c))
        return step::corrupt;
      std::uint32_t n = 0;
      if (!fat_peek(c, n, miss))
        return step::miss;
      if (!l_.valid_cluster(n))
        return step::corrupt; // the chain ends (or breaks) before the size does
      f.cached_cluster = n;
      ++f.cached_index;
    }
    if (!l_.valid_cluster(f.cached_cluster))
      return step::corrupt;
    out = f.cached_cluster;
    return step::ok;
  }

  // Clusters in the FAT chain from `first` (bounded: a loop is corrupt).
  task<result<std::uint32_t>> chain_length(std::uint32_t first) {
    std::uint32_t n = 0;
    for (std::uint32_t c = first;;) {
      if (!l_.valid_cluster(c) || n >= l_.cluster_count)
        co_return std::unexpected(error::corrupt);
      ++n;
      std::uint32_t v = 0;
      std::uint64_t m = 0;
      while (!fat_peek(c, v, m))
        if (auto r = co_await load(m, kind::alloc); !r)
          co_return std::unexpected(r.error());
      if (v == fat_eoc)
        co_return n;
      c = v;
    }
  }
  // Whether the chain from `first` is `count` consecutive clusters (true) or another
  // valid chain of at least that many (false); corrupt if it breaks first.
  task<result<bool>> chain_is_run(std::uint32_t first, std::uint32_t count) {
    bool run = true;
    std::uint32_t c = first;
    for (std::uint32_t i = 0; i < count; ++i) {
      if (!l_.valid_cluster(c))
        co_return std::unexpected(error::corrupt);
      if (c != first + i)
        run = false;
      if (i + 1 == count)
        break;
      std::uint32_t v = 0;
      std::uint64_t m = 0;
      while (!fat_peek(c, v, m))
        if (auto r = co_await load(m, kind::alloc); !r)
          co_return std::unexpected(r.error());
      c = v;
    }
    co_return run;
  }

  task<result<std::size_t>> write_bytes(file& f, std::uint64_t offset,
                                        std::span<const std::byte> data) {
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
    // Zero the gap between the valid data and the write, then the data, a sector at a time.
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
      std::uint64_t n = ss_ - in_sector;
      const std::uint64_t left = gap ? offset - pos : data.size() - done;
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
        std::memcpy(s + in_sector, data.data() + done, static_cast<std::size_t>(n));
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

  // --- entry sets ------------------------------------------------------------------------------
  struct new_entry {
    std::uint16_t attributes = 0;
    std::uint32_t first_cluster = 0;
    std::uint64_t size = 0, valid = 0;
    bool contiguous = false;
    bool keep_times = false;
    std::uint32_t create_time = 0, modify_time = 0;
  };

  file to_file(const entry_info& e) const noexcept {
    file f;
    f.first_cluster = e.first_cluster;
    f.size = e.size;
    f.valid = e.valid;
    f.attributes = e.attributes;
    f.contiguous = e.contiguous;
    f.create_time = e.create_time;
    const std::uint64_t n = e.first_cluster == 0 ? 0 : clusters_for(e.size);
    f.clusters = n > l_.cluster_count ? l_.cluster_count + 1 : static_cast<std::uint32_t>(n);
    if (f.is_dir() && f.size > max_dir_bytes) // past the limit: what is there is not read
      f.size = f.valid = max_dir_bytes;
    f.slots = e.slots;
    f.slot_count = e.slot_count;
    return f;
  }

  // Brings every sector of the set at `slots` into the cache and copies its bytes.
  task<result<void>> gather(const std::array<slot_pos, max_set_entries>& slots, std::uint8_t count,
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
  // Writes entries [from, to) of `buf` to their slots (all cached by gather or found free).
  task<result<void>> put_entries(const std::array<slot_pos, max_set_entries>& slots,
                                 std::uint8_t from, std::uint8_t to, const set_bytes& buf) {
    for (std::uint8_t i = from; i < to; ++i) {
      std::byte* s = fast(slots[i].lba, kind::dir, access::write);
      if (s == nullptr) {
        auto r = co_await sector(slots[i].lba, kind::dir, access::write);
        if (!r)
          co_return std::unexpected(r.error());
        s = *r;
      }
      std::memcpy(s + slots[i].offset, buf.data() + 32 * i, 32);
    }
    co_return result<void>{};
  }

  void fill_stream(std::byte* st, const file& f) const noexcept {
    std::uint8_t flags = 1; // AllocationPossible
    if (f.contiguous && f.first_cluster != 0)
      flags |= 2; // NoFatChain
    st[1] = std::byte{flags};
    store_le64(st + 8, f.valid);
    store_le32(st + 20, f.first_cluster);
    store_le64(st + 24, f.size);
  }

  // Writes a file's sizes, first cluster, NoFatChain, attributes and modify time into its
  // set (the file and stream entries; the checksum covers the whole set).
  task<result<void>> update_entry(file& f) {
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

  // Marks every entry of the set not in use.
  task<result<void>> delete_set(const entry_info& e) {
    for (std::uint8_t i = 0; i < e.slot_count; ++i) {
      std::byte* s = fast(e.slots[i].lba, kind::dir, access::write);
      if (s == nullptr) {
        auto r = co_await sector(e.slots[i].lba, kind::dir, access::write);
        if (!r)
          co_return std::unexpected(r.error());
        s = *r;
      }
      s[e.slots[i].offset] &= std::byte{0x7f};
    }
    co_return result<void>{};
  }

  // The next entry of the directory from the cache: ok (`p` set, the cursor moved on); eoc
  // (the end of the directory's clusters); miss (the FAT sector `miss`; the cursor did not
  // move); corrupt.
  step dir_step(dir_cursor& c, slot_pos& p, std::uint64_t& miss) noexcept {
    if (c.done)
      return step::end;
    if (c.index >= c.dir.size / 32)
      return step::eoc;
    const std::uint64_t byte = c.index * 32;
    std::uint32_t cl = 0;
    if (const step st = cluster_step(c.dir, cluster_index(byte), cl, miss); st != step::ok)
      return st;
    const std::uint64_t in = byte & (l_.cluster_bytes - 1);
    p = {l_.cluster_sector(cl) + (in >> l_.sector_shift),
         static_cast<std::uint32_t>(in & (ss_ - 1))};
    ++c.index;
    return step::ok;
  }

  // A directory scan's state between entries: the set being assembled.
  struct scan_state {
    entry_info e;
    set_bytes buf{};
    name16 units;
    std::uint8_t count = 0, total = 0, broken_n = 0;
    std::uint8_t benign_left = 0;            // secondaries left in a benign primary's set (6.3.2)
    std::uint32_t bad_sets = 0, orphans = 0; // for the checker
    // For repair: scan_step stops at each broken set or orphan (step::broken, its entries in
    // e.slots[0, broken_n)). orphan() is the one answer for check() and repair(): false for
    // a benign primary's secondary (kept, 8.2), true for one of no set (counted, deleted).
    bool stop_on_broken = false;
    bool orphan() noexcept { return benign_left != 0 ? (--benign_left, false) : (++orphans, true); }
  };

  // The set in s.buf (s.total entries): checked, decoded into s.e and s.units.
  bool finish_set(scan_state& s) const noexcept {
    const std::byte* b = s.buf.data();
    if (std::to_integer<std::uint8_t>(b[32]) != entry_type::stream)
      return false;
    if (set_checksum({b, std::size_t{s.total} * 32}) != load_le16(b + 2))
      return false;
    const std::uint8_t len = std::to_integer<std::uint8_t>(b[32 + 3]);
    const std::size_t names = (std::size_t{len} + 14) / 15;
    if (len == 0 || 2 + names > s.total)
      return false;
    s.units.size = len;
    for (std::size_t k = 0; k < names; ++k) {
      const std::byte* n = b + 32 * (2 + k);
      if (std::to_integer<std::uint8_t>(n[0]) != entry_type::name)
        return false;
      for (std::size_t i = 0; i < 15 && k * 15 + i < len; ++i)
        s.units.units[k * 15 + i] = static_cast<char16_t>(load_le16(n + 2 + 2 * i));
    }
    entry_info& e = s.e;
    e.attributes = load_le16(b + 4);
    e.create_time = load_le32(b + 8);
    e.modify_time = load_le32(b + 12);
    const std::uint8_t flags = std::to_integer<std::uint8_t>(b[32 + 1]);
    e.contiguous = (flags & 2) != 0;
    e.valid = load_le64(b + 32 + 8);
    e.first_cluster = load_le32(b + 32 + 20);
    e.size = load_le64(b + 32 + 24);
    if (e.first_cluster == 0) // no allocation: nothing to read
      e.size = e.valid = 0;
    std::uint16_t h = 0;
    for (std::size_t i = 0; i < len; ++i) {
      const char16_t u = up_.up(s.units.units[i]);
      h = sum16(h, static_cast<std::uint8_t>(u & 0xff));
      h = sum16(h, static_cast<std::uint8_t>(u >> 8));
    }
    e.hash_ok = h == load_le16(b + 32 + 4);
    e.name_size = to_utf8(s.units.view(), e.name);
    e.slot_count = s.total;
    return true;
  }

  // Scans on from the cursor through cached sectors to the next valid file entry set: ok
  // (in s.e), end (the end marker or the directory's end), miss (sector `miss` of kind `mk`
  // is needed; the cursor stays at the entry that needs it), corrupt. Broken sets and
  // secondary entries outside a set are skipped (counted in s).
  step scan_step(dir_cursor& c, scan_state& s, std::uint64_t& miss, kind& mk) noexcept {
    // A set that cannot be completed: counted, and for repair reported with its entries.
    const auto drop = [&s]() noexcept {
      ++s.bad_sets;
      s.broken_n = s.count;
      s.count = 0;
      return s.stop_on_broken;
    };
    for (;;) {
      const std::uint64_t at = c.index;
      slot_pos p;
      const step st = dir_step(c, p, miss);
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
      const std::byte* sec = fast(p.lba, kind::dir, access::read);
      if (sec == nullptr) {
        c.index = at;
        miss = p.lba;
        mk = kind::dir;
        return step::miss;
      }
      const std::byte* d = sec + p.offset;
      const auto type = std::to_integer<std::uint8_t>(d[0]);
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
        s.benign_left = type & entry_type::benign ? std::to_integer<std::uint8_t>(d[1]) : 0;
        if (type != entry_type::file)
          continue;
        const std::uint8_t sc = std::to_integer<std::uint8_t>(d[1]);
        if (sc < 2 || sc + 1 > static_cast<int>(max_set_entries)) {
          s.e.slots[0] = p;
          s.count = 1;
          if (drop())
            return step::broken;
          continue;
        }
        s.total = static_cast<std::uint8_t>(sc + 1);
        std::memcpy(s.buf.data(), d, 32);
        s.e.slots[0] = p;
        s.count = 1;
        continue;
      }
      if (s.count == 0) {
        if (s.orphan() && s.stop_on_broken) { // a secondary of no set
          s.e.slots[0] = p;
          s.broken_n = 1;
          return step::broken;
        }
        continue;
      }
      std::memcpy(s.buf.data() + 32 * s.count, d, 32);
      s.e.slots[s.count++] = p;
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

  // The first set in `dir` whose name equals `want` (already up-cased) under the table.
  task<result<entry_info>> search(const file& dir, const name16& want) {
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
      if (s.units.size != want.size)
        continue;
      bool same = true;
      for (std::size_t i = 0; i < want.size && same; ++i)
        same = up_.up(s.units.units[i]) == want.units[i];
      if (same)
        co_return s.e;
    }
  }
  task<result<entry_info>> find(const file& dir, std::string_view name) {
    name16 want;
    if (!to_utf16(name, want) || want.size == 0 || name == "." || name == "..")
      co_return std::unexpected(error::invalid_name);
    for (std::size_t i = 0; i < want.size; ++i)
      want.units[i] = up_.up(want.units[i]);
    co_return co_await search(dir, want);
  }

  task<result<bool>> dir_is_empty(const file& dir) {
    dir_cursor c = list(dir);
    auto e = co_await next(c);
    if (e)
      co_return false;
    if (e.error() == error::not_found)
      co_return true;
    co_return std::unexpected(e.error());
  }

  // Splits `path` into its directory (resolved into `dir`) and its last component. With
  // `forbid` nonzero, passing through the directory whose first cluster it is fails with
  // invalid_argument (a directory moved into itself). `up`, when given, receives the
  // directory's own parent (the root for the root).
  task<result<void>> walk_to_parent(std::string_view path, file& dir, std::string_view& leaf,
                                    std::uint32_t forbid, file* up = nullptr) {
    dir = root();
    if (up != nullptr)
      *up = root();
    leaf = {};
    std::size_t i = 0;
    for (;;) {
      while (i < path.size() && path[i] == '/')
        ++i;
      if (i == path.size())
        co_return result<void>{};
      std::size_t j = i; // not find(): it calls memchr, which freestanding runtimes lack
      while (j < path.size() && path[j] != '/')
        ++j;
      const std::string_view part{path.data() + i, j - i}; // not substr(): it can throw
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
      if (forbid != 0 && e->first_cluster == forbid)
        co_return std::unexpected(error::invalid_argument);
      if (up != nullptr)
        *up = dir;
      dir = to_file(*e);
      i = k;
    }
  }

  // A run of `total` free entries in `dir`, not crossing a sector boundary when the set
  // fits in one sector: true with `slots` set. When the directory has none, it grows by a
  // zeroed cluster if `may_grow` (its own set moved within `up`, its parent, by
  // move_set()), else false. `dir` is updated as it grows.
  task<result<bool>> free_run(file& dir, const file* up, std::uint8_t total,
                              std::array<slot_pos, max_set_entries>& slots, bool may_grow) {
    const bool one_sector = std::uint32_t{total} * 32 <= ss_;
    dir_cursor c = list(dir);
    std::uint8_t run = 0;
    for (;;) {
      slot_pos p;
      std::uint64_t m = 0;
      const step st = dir_step(c, p, m);
      if (st == step::miss) {
        if (auto r = co_await load(m, kind::alloc); !r)
          co_return std::unexpected(r.error());
        continue;
      }
      if (st == step::corrupt)
        co_return std::unexpected(error::corrupt);
      if (st == step::eoc) { // grow the directory by a zeroed cluster
        if (!may_grow)
          co_return false;
        if (c.dir.size + l_.cluster_bytes > max_dir_bytes)
          co_return std::unexpected(error::no_space);
        if (auto r = co_await grow(c.dir, c.dir.clusters + 1, true); !r)
          co_return std::unexpected(r.error());
        c.dir.size += l_.cluster_bytes;
        c.dir.valid = c.dir.size;
        if (c.dir.root) {
          root_.first_cluster = c.dir.first_cluster;
          root_.clusters = c.dir.clusters;
          root_.size = root_.valid = c.dir.size;
        } else if (auto r = co_await move_set(c.dir, up); !r) {
          co_return std::unexpected(r.error());
        }
        dir = c.dir;
        continue;
      }
      if (st != step::ok)
        co_return std::unexpected(error::corrupt);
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
      const std::byte* s = fast(p.lba, kind::dir, access::read);
      if (s == nullptr) {
        auto r = co_await sector(p.lba, kind::dir, access::read);
        if (!r)
          co_return std::unexpected(r.error());
        s = *r;
      }
      if (!(std::to_integer<std::uint8_t>(s[p.offset]) & entry_type::in_use)) {
        slots[run++] = p;
        if (run == total)
          co_return true;
      } else {
        run = 0;
      }
    }
  }

  // A directory grew: its set takes the new length. Updated in place, a torn sector would
  // invalidate the set and with it the directory and everything below; so the set is
  // copied with the new length into free entries of `up` (its parent), the copy made
  // durable (a sync), then the old set deleted (another sync). A cut leaves the old length
  // (the new cluster's entries unseen), the new one, or both (two sets naming the
  // directory: the duplicate the checker reports). When `up` has no free run without
  // growing (and is not the root), the set is updated in place.
  task<result<void>> move_set(file& d, const file* up) {
    if (up == nullptr)
      co_return co_await update_entry(d);
    set_bytes buf;
    if (auto r = co_await gather(d.slots, d.slot_count, buf); !r)
      co_return r;
    if (std::to_integer<std::uint8_t>(buf[0]) != entry_type::file ||
        std::to_integer<std::uint8_t>(buf[32]) != entry_type::stream)
      co_return std::unexpected(error::corrupt);
    store_le32(buf.data() + 12, time_);
    fill_stream(buf.data() + 32, d);
    store_le16(buf.data() + 2, set_checksum({buf.data(), std::size_t{d.slot_count} * 32}));
    file parent = *up;
    std::array<slot_pos, max_set_entries> slots{};
    auto found = co_await free_run(parent, nullptr, d.slot_count, slots, parent.root);
    if (!found)
      co_return std::unexpected(found.error());
    if (!*found)
      co_return co_await update_entry(d);
    if (auto r = co_await put_entries(slots, 0, d.slot_count, buf); !r)
      co_return r;
    if (auto r = co_await sync(); !r)
      co_return r;
    entry_info old;
    old.slots = d.slots;
    old.slot_count = d.slot_count;
    if (auto r = co_await delete_set(old); !r)
      co_return r;
    d.slots = slots;
    co_return co_await sync(); // the window with two sets ends here
  }

  // Makes the entry set for `name` in `dir` (whose parent is `up`; null for the root).
  task<result<entry_info>> create_entry(const file& dir, const file* up, std::string_view name,
                                        const new_entry& ne) {
    name16 n;
    if (!to_utf16(name, n) || !valid_name(n.view()))
      co_return std::unexpected(error::invalid_name);
    const auto names = static_cast<std::uint8_t>((n.size + 14) / 15);
    const auto total = static_cast<std::uint8_t>(2 + names);
    entry_info e;
    file where = dir;
    if (auto r = co_await free_run(where, up, total, e.slots, true); !r)
      co_return std::unexpected(r.error());
    // The set's bytes.
    set_bytes buf{};
    std::byte* fe = buf.data();
    fe[0] = std::byte{entry_type::file};
    fe[1] = std::byte{static_cast<std::uint8_t>(total - 1)};
    store_le16(fe + 4, ne.attributes);
    const std::uint32_t created = ne.keep_times ? ne.create_time : time_;
    const std::uint32_t modified = ne.keep_times ? ne.modify_time : time_;
    store_le32(fe + 8, created);
    store_le32(fe + 12, modified);
    store_le32(fe + 16, time_);
    std::byte* st = buf.data() + 32;
    st[0] = std::byte{entry_type::stream};
    st[3] = std::byte{static_cast<std::uint8_t>(n.size)};
    std::uint16_t h = 0;
    for (std::size_t i = 0; i < n.size; ++i) {
      const char16_t u = up_.up(n.units[i]);
      h = sum16(h, static_cast<std::uint8_t>(u & 0xff));
      h = sum16(h, static_cast<std::uint8_t>(u >> 8));
    }
    store_le16(st + 4, h);
    file f;
    f.first_cluster = ne.first_cluster;
    f.size = ne.size;
    f.valid = ne.valid;
    f.contiguous = ne.contiguous;
    fill_stream(st, f);
    for (std::uint8_t k = 0; k < names; ++k) {
      std::byte* d = buf.data() + 32 * (2 + k);
      d[0] = std::byte{entry_type::name};
      for (std::size_t i = 0; i < 15; ++i) {
        const std::size_t u = std::size_t{k} * 15 + i;
        store_le16(d + 2 + 2 * i, u < n.size ? static_cast<std::uint16_t>(n.units[u]) : 0);
      }
    }
    store_le16(fe + 2, set_checksum({buf.data(), std::size_t{total} * 32}));
    if (auto r = co_await put_entries(e.slots, 0, total, buf); !r)
      co_return std::unexpected(r.error());
    e.attributes = ne.attributes;
    e.first_cluster = ne.first_cluster;
    e.size = ne.size;
    e.valid = ne.valid;
    e.contiguous = ne.contiguous && ne.first_cluster != 0;
    e.create_time = created;
    e.modify_time = modified;
    e.slot_count = total;
    e.name_size = to_utf8(n.view(), e.name);
    co_return e;
  }

  D* dev_ = nullptr;
  std::span<std::byte> mem_{};
  std::uint32_t ss_ = 512;
  layout l_{};
  file root_{}, bm_{}, upf_{};
  upcase_map up_{};
  std::uint32_t up_sum_ = 0;
  std::array<char, 33> label_{};
  std::size_t label_size_ = 0;
  std::array<cache_entry, CacheSectors> cache_{};
  std::uint64_t clock_ = 0;
  bool ro_ = false, was_dirty_ = false, set_dirty_flag_ = false, need_flush_ = false,
       needs_repair_ = false;
  std::uint32_t next_free_ = 2, alloc_tried_ = 0;
  std::uint32_t time_ = timestamp(1980, 1, 1);
  volume_stats stats_{};
};

} // namespace vtr::exfat
