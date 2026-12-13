// FAT12, FAT16 and FAT32 file systems with long file names (Microsoft FAT specification,
// 2005-08-30), read and write, over any io::block_device (decision 0051).
//
// A volume<D, CacheSectors> mounts a block device (a whole disk or a partition through
// block::slice), keeps a fixed sector cache in caller memory, and offers path-based
// operations as coroutines: open (create, truncate, exclusive), read, write (extending,
// with holes zero-filled), truncate, remove (files and empty directories), mkdir, stat,
// directory listing, sync and unmount. Names are UTF-8 in the API, stored as long names
// (UTF-16) with a generated 8.3 short name, or as a short name alone when the name is one.
//
// Order of writes, and what power loss leaves (FAT has no journal: README "Crash
// consistency"): dirty sectors are written in three groups, each followed by a device
// flush: file data and the sectors of clusters allocated since the last sync, then the
// FATs (every copy) and FSInfo, then directory sectors. A dirty FAT or directory sector
// evicted from the cache makes a full sync. remove() and a shrinking truncate() make the
// directory change durable (a sync) before the clusters are freed, so a cluster is never
// referenced by an old entry and a new file at once. While mounted for writing, the
// volume's dirty flag (FAT16, FAT32) is set on disk and cleared by unmount().
//
// Ownership: the volume owns its cache memory (the caller's span, which must outlive it)
// and lends sectors to the device one request at a time, awaiting each; operations are
// not cancellable and must each run to completion before the volume is destroyed. Data
// moves through the cache between the device and the caller's leases. A file handle is
// a plain value; two handles writing one file, or a handle to a removed file, are not
// supported (the README lists it). Operations on one volume must not run concurrently
// (one at a time: the API does not lock).
//
// Stack depth: work on sectors already in the cache is done by plain functions (fast(),
// fat_peek(), dir_step(), scan_step(), cluster_step(), alloc_step()); a coroutine is
// awaited only to bring a sector in, which suspends on the device. Without that, every
// loop iteration that awaited a sub-task completing at once would nest a frame on the
// stack where symmetric transfer is not a tail call (GCC at -O0), and a directory scan
// of a few thousand cached slots overflowed it.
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
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/fat/name.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::fat {

enum class error : std::uint8_t {
  io = 1,      // the device failed a request
  not_fat,     // no FAT boot sector, or a BPB with values out of range
  unsupported, // a sector size other than the device's block size, ...
  corrupt,     // a structure that cannot be right (a chain loop, a cluster out of range)
  not_found,
  exists,
  not_dir,
  is_dir,
  not_empty,
  no_space, // no free cluster or directory entry
  invalid_name,
  too_large, // a file past 4 GiB - 1
  read_only,
  invalid_argument, // a bad path or offset, a lease with no room
  needs_repair,     // found dirty at mount: writes wait for repair() (check.hpp)
};
template <class T>
using result = std::expected<T, error>;

enum class fat_type : std::uint8_t { fat12, fat16, fat32 };

namespace attr {
inline constexpr std::uint8_t read_only = 0x01, hidden = 0x02, system = 0x04, volume_id = 0x08,
                              directory = 0x10, archive = 0x20, long_name = 0x0f;
}

// The geometry a boot sector describes.
struct layout {
  fat_type type = fat_type::fat12;
  std::uint32_t sector_size = 0, sectors_per_cluster = 0, cluster_bytes = 0;
  std::uint64_t total_sectors = 0;
  std::uint32_t reserved = 0, fat_sectors = 0; // per copy
  std::uint8_t num_fats = 0, active_fat = 0;
  bool mirrored = true; // FAT32 ExtFlags bit 7 clear: every copy is written
  std::uint32_t root_entries = 0, root_sectors = 0; // FAT12/16 fixed root directory
  std::uint64_t root_start = 0, data_start = 0;
  std::uint32_t cluster_count = 0; // clusters 2 .. cluster_count + 1
  std::uint32_t root_cluster = 0;  // FAT32
  std::uint32_t fsinfo_sector = 0; // FAT32, 0: none
  std::uint32_t volume_id = 0;
  std::array<std::uint8_t, 11> label{};
  std::uint8_t media = 0xf8;

  [[nodiscard]] std::uint64_t cluster_sector(std::uint32_t c) const noexcept {
    return data_start + std::uint64_t{c - 2} * sectors_per_cluster;
  }
  [[nodiscard]] bool valid_cluster(std::uint32_t c) const noexcept {
    return c >= 2 && c - 2 < cluster_count;
  }
  [[nodiscard]] std::uint32_t eoc() const noexcept {
    return type == fat_type::fat12 ? 0xfff : type == fat_type::fat16 ? 0xffff : 0x0fffffff;
  }
  [[nodiscard]] std::uint32_t bad() const noexcept { return eoc() - 8; }
  // A FAT value that ends a chain (>= 0xFF8, 0xFFF8, 0x0FFFFFF8).
  [[nodiscard]] bool is_eoc(std::uint32_t v) const noexcept { return v >= eoc() - 7; }
};

// The type by cluster count (spec section 3.5: the count decides, nothing else).
constexpr fat_type type_for(std::uint32_t clusters) noexcept {
  return clusters < 4085 ? fat_type::fat12 : clusters < 65525 ? fat_type::fat16 : fat_type::fat32;
}

// Parses and checks a boot sector (spec section 3) for a device of `device_blocks`
// blocks of `block_size` bytes. Untrusted input: every field is range-checked.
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

// Where a 32-byte directory slot is.
struct slot_pos {
  std::uint64_t lba = 0;
  std::uint32_t offset = 0;
};

// A directory entry as listed or found.
struct entry_info {
  short_name sname{};
  std::uint8_t attributes = 0;
  std::uint8_t nt_flags = 0;
  std::uint32_t size = 0;
  std::uint32_t first_cluster = 0;
  std::uint16_t write_date = 0, write_time = 0;
  std::array<char, max_name_bytes> name{}; // UTF-8 (the long name, else the short one)
  std::size_t name_size = 0;
  bool has_long_name = false;
  // Its slots: the long-name ones in order, then the short one (last).
  std::array<slot_pos, 21> slots{};
  std::uint8_t slot_count = 0;
  [[nodiscard]] std::string_view name_view() const noexcept { return {name.data(), name_size}; }
  [[nodiscard]] bool is_dir() const noexcept { return attributes & attr::directory; }
  [[nodiscard]] slot_pos where() const noexcept { return slots[slot_count - 1]; }
};

// A directory to iterate (dir_cursor) or a file to read and write (file).
struct file {
  std::uint32_t first_cluster = 0;
  std::uint32_t size = 0;
  std::uint8_t attributes = 0;
  slot_pos entry{}; // its short entry; lba 0 for the root directory
  bool root = false;
  bool writable = true; // open_mode::write
  // The cluster at `cached_index` of the chain (0 if none yet): sequential access walks
  // on from it.
  std::uint32_t cached_index = 0, cached_cluster = 0;
  [[nodiscard]] bool is_dir() const noexcept { return root || (attributes & attr::directory); }
};

struct dir_cursor {
  std::uint32_t first_cluster = 0; // 0 with fixed_root: the FAT12/16 root directory
  bool fixed_root = false;
  std::uint32_t cluster = 0; // current cluster (chains)
  std::uint64_t index = 0;   // next slot's index in the directory
  bool done = false;
};

struct open_mode {
  bool create = false;    // create the file when it does not exist
  bool exclusive = false; // with create: fail with exists when it does
  bool truncate = false;  // cut an existing file to 0 bytes
  bool write = true;      // false: writes through this handle fail with read_only
};

struct mount_options {
  bool read_only = false;
  // Date and time written into entries (spec 4.4 encoding: date = (year - 1980) << 9 |
  // month << 5 | day, time = hour << 11 | minute << 5 | second / 2). The composition sets
  // them from its clock with set_time(); the default is 1980-01-01 00:00.
  std::uint16_t date = (1 << 5) | 1, time = 0;
};

struct volume_stats {
  std::uint64_t sector_reads = 0, sector_writes = 0, cache_hits = 0, evictions = 0,
                metadata_evictions = 0, // evictions that forced a full sync
      syncs = 0, flushes = 0;
};

template <class V>
struct checker;

// CacheSectors: sectors the cache holds (at least 4: an allocation needs the FAT sectors
// of two entries in the cache at once, each of which may straddle two sectors on FAT12);
// `cache` memory must be CacheSectors * sector size bytes, aligned to the device's
// buffer_alignment.
template <io::block_device D, std::size_t CacheSectors = 8>
class volume {
  static_assert(CacheSectors >= 4);
  template <class V>
  friend struct checker;
  enum class kind : std::uint8_t { data, fat, dir, boot };
  enum class access : std::uint8_t { read, write, overwrite };
  struct cache_entry {
    std::uint64_t lba = 0;
    std::uint64_t age = 0;
    kind k = kind::data;
    bool valid = false, dirty = false, fresh = false;
  };
  // What a step over cached sectors ended with.
  enum class step : std::uint8_t { ok, end, miss, eoc, corrupt, no_space };

public:
  volume() noexcept = default;
  volume(const volume&) = delete;
  volume& operator=(const volume&) = delete;

  [[nodiscard]] const layout& geometry() const noexcept { return l_; }
  [[nodiscard]] bool mounted() const noexcept { return dev_ != nullptr; }
  [[nodiscard]] bool read_only() const noexcept { return ro_; }
  // The dirty flag was set when mounted: the volume was not unmounted cleanly.
  [[nodiscard]] bool was_dirty() const noexcept { return was_dirty_; }
  // Mounted for writing but found dirty: what a power cut may have left (a chain into a
  // free cluster) turns into a cross-link at the next allocation, so every write fails
  // with needs_repair until repair() (check.hpp) has run.
  [[nodiscard]] bool needs_repair() const noexcept { return needs_repair_; }
  [[nodiscard]] const volume_stats& stats() const noexcept { return stats_; }
  // Free clusters, when known (FSInfo at mount, kept up to date): 0xFFFFFFFF if unknown.
  [[nodiscard]] std::uint32_t free_hint() const noexcept { return free_count_; }
  void set_time(std::uint16_t date, std::uint16_t time) noexcept {
    date_ = date;
    time_ = time;
  }
  D& device() const noexcept { return *dev_; }

  // --- mount and unmount -------------------------------------------------------------------
  task<result<void>> mount(D& dev, std::span<std::byte> cache, mount_options o = {}) {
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
    need_flush_ = fsinfo_dirty_ = set_dirty_flag_ = was_dirty_ = false;
    l_ = {};
    l_.sector_size = ss_; // for the first read
    l_.total_sectors = g.block_count;
    ro_ = true; // nothing is written before the boot sector is checked
    auto boot = co_await sector(0, kind::boot, access::read);
    if (!boot)
      co_return fail_mount(boot.error());
    auto parsed = parse_boot_sector({*boot, ss_}, ss_, g.block_count);
    if (!parsed)
      co_return fail_mount(parsed.error());
    l_ = *parsed;
    ro_ = o.read_only || g.read_only;
    date_ = o.date;
    time_ = o.time;
    free_count_ = 0xffffffffu;
    next_free_ = 2;
    if (l_.type == fat_type::fat32 && l_.fsinfo_sector != 0) {
      auto fi = co_await sector(l_.fsinfo_sector, kind::boot, access::read);
      if (!fi)
        co_return fail_mount(fi.error());
      const std::byte* p = *fi;
      if (load_le32(p) == 0x41615252 && load_le32(p + 484) == 0x61417272 &&
          load_le32(p + 508) == 0xaa550000) {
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
      auto dirty = co_await dirty_flag();
      if (!dirty)
        co_return fail_mount(dirty.error());
      was_dirty_ = *dirty;
    }
    // A power cut may have written FSInfo and lost FAT sectors (one sync group): its count
    // is not trusted on a dirty volume.
    if (was_dirty_)
      free_count_ = 0xffffffffu;
    if (!ro_ && !was_dirty_) {
      if (auto r = co_await set_dirty_flag(true); !r)
        co_return fail_mount(r.error());
      set_dirty_flag_ = true;
    }
    needs_repair_ = !ro_ && was_dirty_;
    // FAT32's root chain is allocated: a cluster of it the FAT calls free would go to the
    // next file, and mkdir zeroes what it takes (P12S-20).
    if (!ro_ && !needs_repair_ && l_.type == fat_type::fat32) {
      std::uint32_t c = l_.root_cluster;
      for (std::uint32_t steps = 0;; ++steps) {
        std::uint32_t n = 0;
        std::uint64_t m = 0;
        while (!fat_peek(c, n, m))
          if (auto r = co_await load(m, kind::fat); !r)
            co_return fail_mount(r.error());
        if (l_.is_eoc(n))
          break;
        if (!l_.valid_cluster(n) || steps > l_.cluster_count) { // free, bad, a loop
          needs_repair_ = true;
          break;
        }
        c = n;
      }
    }
    co_return result<void>{};
  }

  // Writes everything back (sync), clears the dirty flag its mount set (a volume found
  // dirty stays dirty: it still needs a repair), and forgets the device. After an error
  // the volume stays mounted.
  task<result<void>> unmount() {
    if (dev_ == nullptr)
      co_return std::unexpected(error::invalid_argument);
    if (!ro_) {
      if (auto r = co_await sync(); !r) // everything else first
        co_return r;
      if (set_dirty_flag_)
        if (auto r = co_await set_dirty_flag(false); !r)
          co_return r;
    }
    dev_ = nullptr;
    set_dirty_flag_ = needs_repair_ = false;
    co_return result<void>{};
  }

  // Writes every dirty sector in three groups, each followed by a device flush: data (and
  // fresh clusters), the FATs and FSInfo, directories.
  task<result<void>> sync() {
    if (ro_ || dev_ == nullptr)
      co_return result<void>{};
    ++stats_.syncs;
    // need_flush_ is set by every write, including data evicted between syncs: the
    // first group's flush also covers those, so nothing written earlier can land after
    // the FAT that names it.
    for (kind k : {kind::data, kind::fat, kind::dir}) {
      if (k == kind::fat && fsinfo_dirty_ && l_.fsinfo_sector != 0) {
        if (auto r = co_await write_fsinfo(); !r)
          co_return r;
      }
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
  [[nodiscard]] file root() const noexcept {
    file f;
    f.root = true;
    f.attributes = attr::directory;
    f.first_cluster = l_.type == fat_type::fat32 ? l_.root_cluster : 0;
    return f;
  }

  // The entry at `path` ("/a/b/c"; empty components skipped; "." and ".." are not
  // resolved and fail with invalid_name).
  task<result<entry_info>> stat(std::string_view path) {
    file dir = root();
    std::string_view leaf;
    if (auto r = co_await walk_to_parent(path, dir, leaf); !r)
      co_return std::unexpected(r.error());
    if (leaf.empty())
      co_return std::unexpected(error::invalid_argument); // the root has no entry
    co_return co_await find(dir, leaf);
  }

  task<result<file>> open(std::string_view path, open_mode m = {}) {
    if (m.create || m.truncate)
      if (auto w = may_write(); !w)
        co_return std::unexpected(w.error());
    file dir = root();
    std::string_view leaf;
    if (auto r = co_await walk_to_parent(path, dir, leaf); !r)
      co_return std::unexpected(r.error());
    if (leaf.empty())
      co_return root();
    auto e = co_await find(dir, leaf);
    if (!e && e.error() == error::not_found && m.create) {
      auto c = co_await create_entry(dir, leaf, attr::archive, 0);
      if (!c)
        co_return std::unexpected(c.error());
      e = std::move(c);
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
    file dir = root();
    std::string_view leaf;
    if (auto r = co_await walk_to_parent(path, dir, leaf); !r)
      co_return std::unexpected(r.error());
    if (leaf.empty())
      co_return std::unexpected(error::exists);
    if (auto e = co_await find(dir, leaf); e)
      co_return std::unexpected(error::exists);
    else if (e.error() != error::not_found)
      co_return std::unexpected(e.error());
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
    auto e = co_await create_entry(dir, leaf, attr::directory, *c);
    if (!e) {
      (void)co_await free_chain(*c);
      co_return std::unexpected(e.error());
    }
    co_return to_file(*e);
  }

  // Removes a file or an empty directory. The entry's removal is made durable (a sync)
  // before its clusters are freed.
  task<result<void>> remove(std::string_view path) {
    if (auto w = may_write(); !w)
      co_return w;
    file dir = root();
    std::string_view leaf;
    if (auto r = co_await walk_to_parent(path, dir, leaf); !r)
      co_return std::unexpected(r.error());
    if (leaf.empty())
      co_return std::unexpected(error::invalid_argument);
    auto e = co_await find(dir, leaf);
    if (!e)
      co_return std::unexpected(e.error());
    if (e->is_dir()) {
      auto empty = co_await dir_is_empty(to_file(*e));
      if (!empty)
        co_return std::unexpected(empty.error());
      if (!*empty)
        co_return std::unexpected(error::not_empty);
    }
    for (std::uint8_t i = 0; i < e->slot_count; ++i) {
      std::byte* s = fast(e->slots[i].lba, kind::dir, access::write);
      if (s == nullptr) {
        auto r = co_await sector(e->slots[i].lba, kind::dir, access::write);
        if (!r)
          co_return std::unexpected(r.error());
        s = *r;
      }
      s[e->slots[i].offset] = std::byte{0xe5};
    }
    if (auto r = co_await sync(); !r)
      co_return r;
    if (e->first_cluster != 0)
      if (auto r = co_await free_chain(e->first_cluster); !r)
        co_return r;
    co_return result<void>{};
  }

  // --- directories -----------------------------------------------------------------------------
  [[nodiscard]] dir_cursor list(const file& dir) const noexcept {
    dir_cursor c;
    c.fixed_root = dir.root && l_.type != fat_type::fat32;
    c.first_cluster = dir.root && l_.type == fat_type::fat32 ? l_.root_cluster : dir.first_cluster;
    c.cluster = c.first_cluster;
    return c;
  }
  // The next entry (long name assembled; "." and "..", volume labels and deleted entries
  // skipped), or not_found at the end.
  task<result<entry_info>> next(dir_cursor& c) {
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
        if (!is_dot(s.e.sname))
          co_return s.e;
        s.reset();
        continue;
      default:
        co_return std::unexpected(error::not_found);
      }
    }
  }

  // --- files -------------------------------------------------------------------------------------
  // Appends up to lease.tailroom() bytes of `f` from `offset` to the lease; the count (0
  // at or past the end).
  task<std::pair<result<std::size_t>, vtr::lease>> read(file& f, std::uint64_t offset,
                                                        vtr::lease l) {
    if (f.is_dir())
      co_return std::pair{result<std::size_t>(std::unexpected(error::is_dir)), std::move(l)};
    if (l.empty())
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

  // Writes the lease's active region at `offset`, extending the file (a gap from the old
  // end is zero-filled). All clusters are allocated before any byte is written: with no
  // space, nothing changes. The lease comes back.
  task<std::pair<result<std::size_t>, vtr::lease>> write(file& f, std::uint64_t offset,
                                                         vtr::lease l) {
    auto r = co_await write_bytes(f, offset, l.bytes(), false);
    co_return std::pair{std::move(r), std::move(l)};
  }

  // Sets the size. Shrinking makes the new size durable (a sync) before the clusters past
  // it are freed; growing zero-fills.
  task<result<void>> truncate(file& f, std::uint64_t size) {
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
    if (keep == 0)
      f.first_cluster = 0;
    f.cached_index = f.cached_cluster = 0;
    if (auto r = co_await update_entry(f); !r)
      co_return r;
    if (auto r = co_await sync(); !r) // the entry no longer reaches the tail
      co_return r;
    if (last != 0)
      if (auto r = co_await fat_put(last, l_.eoc()); !r)
        co_return r;
    if (tail != 0)
      if (auto r = co_await free_chain(tail); !r)
        co_return r;
    co_return result<void>{};
  }

  // --- the FAT
  // ------------------------------------------------------------------------------------
  task<result<std::uint32_t>> fat_get(std::uint32_t n) {
    if (n >= l_.cluster_count + 2)
      co_return std::unexpected(error::corrupt);
    for (;;) {
      std::uint32_t v = 0;
      std::uint64_t m = 0;
      if (fat_peek(n, v, m))
        co_return v;
      if (auto r = co_await load(m, kind::fat); !r)
        co_return std::unexpected(r.error());
    }
  }

private:
  // --- the sector cache
  // ------------------------------------------------------------------------------
  std::byte* memory(std::size_t i) const noexcept { return mem_.data() + i * ss_; }
  static kind group(const cache_entry& e) noexcept { return e.fresh ? kind::data : e.k; }
  std::uint32_t clean_bit() const noexcept {
    return l_.type == fat_type::fat16 ? 0x8000u : 0x08000000u;
  }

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
    const std::uint64_t copies = e.k == kind::fat && l_.mirrored ? l_.num_fats : 1;
    for (std::uint64_t c = 0; c < copies; ++c) {
      // A FAT sector is written to each copy (copy 0's LBA plus c FATs), or to the active
      // copy alone when mirroring is off (its LBA is already the active one's).
      vtr::lease w = vtr::lease::borrow({memory(i), ss_});
      w.commit(ss_);
      const std::uint64_t lba = e.lba + c * l_.fat_sectors;
      need_flush_ = true;
      auto r = co_await dev_->write_blocks(lba, std::move(w));
      ++stats_.sector_writes;
      if (!r.status)
        co_return std::unexpected(error::io);
      // A cached copy of that sector (the checker reads the other copies) stays current.
      if (c != 0)
        for (std::size_t j = 0; j < CacheSectors; ++j)
          if (cache_[j].valid && cache_[j].lba == lba) {
            std::memcpy(memory(j), memory(i), ss_);
            cache_[j].dirty = false;
          }
    }
    e.dirty = false;
    e.fresh = false;
    co_return result<void>{};
  }

  // The cache slot for `lba`, read from the device unless `a` is overwrite (zero-filled
  // then); marked dirty for write and overwrite. A sector past the volume (the device may
  // hold more after it: another partition) is corrupt, never read or written. Every LBA
  // the volume computes from a checked layout is inside it; this also refuses one from a
  // caller's handle (file::entry), and stays true if a layout check is ever loosened.
  task<result<std::byte*>> sector(std::uint64_t lba, kind k, access a) {
    if (dev_ == nullptr)
      co_return std::unexpected(error::invalid_argument);
    if (a != access::read && ro_)
      co_return std::unexpected(error::read_only);
    if (lba >= l_.total_sectors)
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
    // Only dirty metadata: write everything in order, then take the oldest.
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

  static constexpr std::uint32_t fat12_state_byte = 37, fat12_dirty = 0x01;
  task<result<bool>> dirty_flag() {
    if (l_.type == fat_type::fat12) {
      auto s = co_await sector(0, kind::boot, access::read);
      if (!s)
        co_return std::unexpected(s.error());
      co_return (std::to_integer<std::uint32_t>((*s)[fat12_state_byte]) & fat12_dirty) != 0;
    }
    auto f1 = co_await fat_get(1);
    if (!f1)
      co_return std::unexpected(f1.error());
    co_return !(*f1 & clean_bit());
  }
  // Sets or clears the dirty flag and makes it durable (a sync, or for FAT12 the boot
  // sector written and flushed: one byte changes, so a torn write leaves it old or new).
  task<result<void>> set_dirty_flag(bool dirty) {
    if (l_.type != fat_type::fat12) {
      auto f1 = co_await fat_get(1);
      if (!f1)
        co_return std::unexpected(f1.error());
      if (auto r = co_await fat_put(1, dirty ? *f1 & ~clean_bit() : *f1 | clean_bit()); !r)
        co_return r;
      co_return co_await sync();
    }
    auto s = co_await sector(0, kind::boot, access::write);
    if (!s)
      co_return std::unexpected(s.error());
    std::byte& b = (*s)[fat12_state_byte];
    b = dirty ? (b | std::byte{fat12_dirty}) : (b & ~std::byte{fat12_dirty});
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

  // --- the FAT
  // ------------------------------------------------------------------------------------------
  std::uint64_t fat_offset(std::uint32_t n) const noexcept {
    return l_.type == fat_type::fat32   ? std::uint64_t{n} * 4
           : l_.type == fat_type::fat16 ? std::uint64_t{n} * 2
                                        : std::uint64_t{n} + n / 2;
  }
  std::uint64_t fat_lba(std::uint64_t byte) const noexcept {
    const std::uint8_t copy = l_.mirrored ? 0 : l_.active_fat;
    return std::uint64_t{l_.reserved} + std::uint64_t{copy} * l_.fat_sectors + byte / ss_;
  }
  // Entry `n` (< cluster_count + 2) from the cache; false with `miss` the sector to load.
  bool fat_peek(std::uint32_t n, std::uint32_t& v, std::uint64_t& miss) noexcept {
    const std::uint64_t byte = fat_offset(n);
    const std::uint64_t lba = fat_lba(byte);
    const std::uint32_t off = static_cast<std::uint32_t>(byte % ss_);
    const std::byte* s = fast(lba, kind::fat, access::read);
    if (s == nullptr) {
      miss = lba;
      return false;
    }
    if (l_.type == fat_type::fat32) {
      v = load_le32(s + off) & 0x0fffffffu;
      return true;
    }
    if (l_.type == fat_type::fat16) {
      v = load_le16(s + off);
      return true;
    }
    // FAT12: two bytes, perhaps across a sector boundary.
    const std::uint32_t lo = std::to_integer<std::uint32_t>(s[off]);
    std::uint32_t hi;
    if (off + 1 < ss_) {
      hi = std::to_integer<std::uint32_t>(s[off + 1]);
    } else {
      const std::byte* s2 = fast(lba + 1, kind::fat, access::read);
      if (s2 == nullptr) {
        miss = lba + 1;
        return false;
      }
      hi = std::to_integer<std::uint32_t>(s2[0]);
    }
    const std::uint32_t w = lo | (hi << 8);
    v = (n & 1) ? w >> 4 : w & 0xfff;
    return true;
  }
  // Sets entry `n` in the cache (nothing changes unless every sector it touches is there).
  bool fat_poke(std::uint32_t n, std::uint32_t v, std::uint64_t& miss) noexcept {
    const std::uint64_t byte = fat_offset(n);
    const std::uint64_t lba = fat_lba(byte);
    const std::uint32_t off = static_cast<std::uint32_t>(byte % ss_);
    const bool straddles = l_.type == fat_type::fat12 && off + 1 == ss_;
    if (fast(lba, kind::fat, access::read) == nullptr) {
      miss = lba;
      return false;
    }
    if (straddles && fast(lba + 1, kind::fat, access::read) == nullptr) {
      miss = lba + 1;
      return false;
    }
    std::byte* s = fast(lba, kind::fat, access::write);
    if (l_.type == fat_type::fat32) {
      store_le32(s + off, (load_le32(s + off) & 0xf0000000u) | (v & 0x0fffffffu));
      return true;
    }
    if (l_.type == fat_type::fat16) {
      store_le16(s + off, static_cast<std::uint16_t>(v));
      return true;
    }
    std::byte& b0 = s[off];
    std::byte& b1 = straddles ? *fast(lba + 1, kind::fat, access::write) : s[off + 1];
    if (n & 1) {
      b0 = static_cast<std::byte>((std::to_integer<unsigned>(b0) & 0x0f) | ((v << 4) & 0xf0));
      b1 = static_cast<std::byte>((v >> 4) & 0xff);
    } else {
      b0 = static_cast<std::byte>(v & 0xff);
      b1 = static_cast<std::byte>((std::to_integer<unsigned>(b1) & 0xf0) | ((v >> 8) & 0x0f));
    }
    return true;
  }
  task<result<void>> fat_put(std::uint32_t n, std::uint32_t v) {
    if (n >= l_.cluster_count + 2)
      co_return std::unexpected(error::corrupt);
    if (ro_)
      co_return std::unexpected(error::read_only);
    for (;;) {
      std::uint64_t m = 0;
      if (fat_poke(n, v, m))
        co_return result<void>{};
      if (auto r = co_await load(m, kind::fat); !r)
        co_return r;
    }
  }

  // One allocation from the cache: a free cluster marked end of chain and linked after
  // `prev` (0: none), both entries changed only once both are cached. A miss keeps the
  // scan's progress (next_free_, alloc_tried_), so the retry goes on from there.
  // The free count is a hint (spec 5: FSInfo's may be wrong): only the scan says no_space.
  step alloc_step(std::uint32_t prev, std::uint32_t& out, std::uint64_t& miss) noexcept {
    std::uint32_t c = next_free_;
    for (; alloc_tried_ < l_.cluster_count; ++alloc_tried_, ++c) {
      if (!l_.valid_cluster(c))
        c = 2;
      std::uint32_t v = 0, pv = 0;
      if (!fat_peek(c, v, miss)) {
        next_free_ = c;
        return step::miss;
      }
      if (v != 0)
        continue;
      if (prev != 0 && !fat_peek(prev, pv, miss)) {
        next_free_ = c;
        return step::miss;
      }
      if (!fat_poke(c, l_.eoc(), miss)) { // cannot miss: peeked
        next_free_ = c;
        return step::miss;
      }
      if (prev != 0)
        (void)fat_poke(prev, c, miss);
      next_free_ = c + 1;
      alloc_tried_ = 0;
      if (free_count_ == 0)
        free_count_ = 0xffffffffu; // the hint was wrong: unknown from now on
      else if (free_count_ != 0xffffffffu)
        --free_count_;
      fsinfo_dirty_ = true;
      out = c;
      return step::ok;
    }
    alloc_tried_ = 0;
    if (free_count_ != 0) { // the whole FAT scanned: now the count is known
      free_count_ = 0;
      fsinfo_dirty_ = true;
    }
    return step::no_space;
  }

  // A free cluster linked after `prev`; zeroed when asked (its sectors then go out with
  // the data, before the FAT names it).
  task<result<std::uint32_t>> allocate(std::uint32_t prev, bool zero) {
    if (ro_)
      co_return std::unexpected(error::read_only);
    std::uint32_t c = 0;
    for (;;) {
      std::uint64_t m = 0;
      const step st = alloc_step(prev, c, m);
      if (st == step::ok)
        break;
      if (st == step::no_space)
        co_return std::unexpected(error::no_space);
      if (auto r = co_await load(m, kind::fat); !r) {
        alloc_tried_ = 0;
        co_return std::unexpected(r.error());
      }
    }
    if (zero)
      for (std::uint32_t i = 0; i < l_.sectors_per_cluster; ++i)
        if (fast(l_.cluster_sector(c) + i, kind::data, access::overwrite) == nullptr)
          if (auto s = co_await sector(l_.cluster_sector(c) + i, kind::data, access::overwrite); !s)
            co_return std::unexpected(s.error());
    co_return c;
  }

  // Frees the chain from `first` (bounded by the cluster count: a loop is corrupt).
  task<result<void>> free_chain(std::uint32_t first) {
    std::uint32_t c = first;
    for (std::uint32_t steps = 0; l_.valid_cluster(c); ++steps) {
      if (steps > l_.cluster_count)
        co_return std::unexpected(error::corrupt);
      std::uint32_t n = 0;
      std::uint64_t m = 0;
      while (!fat_peek(c, n, m))
        if (auto r = co_await load(m, kind::fat); !r)
          co_return r;
      if (n == 0) // already free: the chain ends here (a damaged volume)
        break;
      while (!fat_poke(c, 0, m))
        if (auto r = co_await load(m, kind::fat); !r)
          co_return r;
      if (free_count_ != 0xffffffffu && ++free_count_ > l_.cluster_count)
        free_count_ = 0xffffffffu; // more free than clusters: the hint was wrong
      fsinfo_dirty_ = true;
      if (l_.is_eoc(n))
        break;
      c = n;
    }
    co_return result<void>{};
  }

  // The cluster at chain index `index` of `f`, walking from its cached position, from the
  // cache; with `extend`, clusters are allocated to reach it (f.first_cluster set when the
  // file had none). Progress is kept in f across misses.
  step cluster_step(file& f, std::uint32_t index, bool extend, std::uint32_t& out,
                    std::uint64_t& miss) noexcept {
    if (f.first_cluster == 0) {
      if (!extend)
        return step::corrupt;
      std::uint32_t a = 0;
      if (const step r = alloc_step(0, a, miss); r != step::ok)
        return r;
      f.first_cluster = a;
      f.cached_index = 0;
      f.cached_cluster = a;
    }
    if (f.cached_cluster == 0 || f.cached_index > index) {
      f.cached_index = 0;
      f.cached_cluster = f.first_cluster;
    }
    while (f.cached_index < index) {
      const std::uint32_t c = f.cached_cluster;
      if (!l_.valid_cluster(c) || f.cached_index > l_.cluster_count)
        return step::corrupt;
      std::uint32_t n = 0;
      if (!fat_peek(c, n, miss))
        return step::miss;
      if (l_.is_eoc(n)) {
        if (!extend)
          return step::corrupt; // the chain is shorter than the size
        if (const step r = alloc_step(c, n, miss); r != step::ok)
          return r;
      } else if (!l_.valid_cluster(n)) {
        return step::corrupt;
      }
      f.cached_cluster = n;
      ++f.cached_index;
    }
    if (!l_.valid_cluster(f.cached_cluster))
      return step::corrupt;
    out = f.cached_cluster;
    return step::ok;
  }
  task<result<std::uint32_t>> cluster_at(file& f, std::uint32_t index, bool extend = false) {
    for (;;) {
      std::uint32_t c = 0;
      std::uint64_t m = 0;
      const step st = cluster_step(f, index, extend, c, m);
      if (st == step::ok)
        co_return c;
      if (st == step::no_space)
        co_return std::unexpected(error::no_space);
      if (st != step::miss)
        co_return std::unexpected(error::corrupt);
      if (auto r = co_await load(m, kind::fat); !r) {
        alloc_tried_ = 0;
        co_return std::unexpected(r.error());
      }
    }
  }

  // The clusters f's chain has, counted up to `want` (it may have more). The walk starts
  // from the handle's cached position, which the last write left at its last cluster, so
  // an append costs a step or two, not a walk from the first cluster (P12S-40); it does not
  // move that position, which the write's first cluster then walks on from. Bounded like
  // cluster_step: a loop is corrupt.
  task<result<std::uint32_t>> chain_reach(const file& f, std::uint32_t want) {
    if (f.first_cluster == 0 || want == 0)
      co_return 0u;
    std::uint32_t index = f.cached_index, c = f.cached_cluster;
    if (c == 0) {
      index = 0;
      c = f.first_cluster;
    }
    for (;;) {
      if (index + 1 >= want)
        co_return want;
      if (!l_.valid_cluster(c) || index > l_.cluster_count)
        co_return std::unexpected(error::corrupt);
      std::uint32_t n = 0;
      std::uint64_t m = 0;
      while (!fat_peek(c, n, m))
        if (auto r = co_await load(m, kind::fat); !r)
          co_return std::unexpected(r.error());
      if (l_.is_eoc(n))
        co_return index + 1;
      if (!l_.valid_cluster(n))
        co_return std::unexpected(error::corrupt);
      c = n;
      ++index;
    }
  }

  // Clusters in the chain from `first` (bounded).
  task<result<std::uint32_t>> chain_length(std::uint32_t first) {
    std::uint32_t n = 0;
    for (std::uint32_t c = first; c != 0;) {
      if (!l_.valid_cluster(c) || n > l_.cluster_count)
        co_return std::unexpected(error::corrupt);
      ++n;
      std::uint32_t v = 0;
      std::uint64_t m = 0;
      while (!fat_peek(c, v, m))
        if (auto r = co_await load(m, kind::fat); !r)
          co_return std::unexpected(r.error());
      c = l_.is_eoc(v) ? 0 : v;
    }
    co_return n;
  }

  task<result<std::size_t>> write_bytes(file& f, std::uint64_t offset,
                                        std::span<const std::byte> data, bool zeros_only) {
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
    // Zero the gap between the old end and the write, then the data, a sector at a time.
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
      std::uint64_t n = ss_ - in_sector;
      const std::uint64_t left = gap ? gap_end - pos : data.size() - done;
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
        std::memcpy(s + in_sector, data.data() + done, static_cast<std::size_t>(n));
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

  // Releases clusters an extension took past the chain's first `had` clusters.
  task<result<void>> undo_extend(file& f, std::uint32_t old_first, std::uint32_t had) {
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

  // --- directory entries
  // ----------------------------------------------------------------------------
  static short_name dot_name(int dots) noexcept {
    short_name s;
    s.fill(' ');
    for (int i = 0; i < dots; ++i)
      s[i] = '.';
    return s;
  }
  static bool is_dot(const short_name& n) noexcept {
    return n[0] == '.' && (n[1] == ' ' || (n[1] == '.' && n[2] == ' '));
  }
  void write_short(std::byte* p, const short_name& n, std::uint8_t attributes,
                   std::uint32_t cluster, std::uint32_t size) const noexcept {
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
  file to_file(const entry_info& e) const noexcept {
    file f;
    f.first_cluster = e.first_cluster;
    f.size = e.is_dir() ? 0 : e.size;
    f.attributes = e.attributes;
    f.entry = e.where();
    return f;
  }
  // Writes a file's size, first cluster, attributes and write time into its entry.
  task<result<void>> update_entry(const file& f) {
    if (f.root)
      co_return result<void>{};
    std::byte* s = fast(f.entry.lba, kind::dir, access::write);
    if (s == nullptr) {
      auto r = co_await sector(f.entry.lba, kind::dir, access::write);
      if (!r)
        co_return std::unexpected(r.error());
      s = *r;
    }
    std::byte* p = s + f.entry.offset;
    p[11] = std::byte{f.attributes};
    store_le16(p + 20, static_cast<std::uint16_t>(f.first_cluster >> 16));
    store_le16(p + 22, time_);
    store_le16(p + 24, date_);
    store_le16(p + 26, static_cast<std::uint16_t>(f.first_cluster));
    store_le32(p + 28, f.is_dir() ? 0 : f.size);
    co_return result<void>{};
  }

  // The slot at the cursor's index in its current cluster; the index moves on.
  slot_pos slot_at(dir_cursor& c) const noexcept {
    const std::uint32_t per_sector = ss_ / 32;
    const std::uint32_t per_cluster = l_.cluster_bytes / 32;
    const std::uint32_t i = static_cast<std::uint32_t>(c.index % per_cluster);
    ++c.index;
    return {l_.cluster_sector(c.cluster) + i / per_sector, (i % per_sector) * 32};
  }
  // The next slot of the directory from the cache: ok (`p` set, the cursor moved on); end
  // (a full fixed root, or done); miss (the FAT sector `miss` is needed; the cursor did
  // not move); eoc (the chain ends at a cluster boundary: the caller ends or grows the
  // directory, then takes slot_at()); corrupt.
  step dir_step(dir_cursor& c, slot_pos& p, std::uint64_t& miss) noexcept {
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

  // A directory scan's state between entries: the long name being assembled.
  struct scan_state {
    entry_info e;
    std::array<char16_t, 260> lfn{};
    std::uint8_t expect = 0, checksum = 0, lfn_slots = 0;
    bool lfn_ok = false;
    std::size_t lfn_len = 0;
    void reset() noexcept {
      e = {};
      lfn_ok = false;
      lfn_slots = 0;
    }
  };
  // Scans on from the cursor through cached sectors to the next live entry (labels and
  // deleted entries skipped; "." and ".." returned): ok (in s.e), end (the end marker or
  // the directory's end), miss (sector `miss` of kind `mk` is needed; the cursor stays at
  // the slot that needs it), corrupt.
  step scan_step(dir_cursor& c, scan_state& s, std::uint64_t& miss, kind& mk) noexcept {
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

  // The first entry of `dir` named `name` (its long name, or its short name as text,
  // compared case-insensitively), or whose short name is `sn`; not_found if none.
  task<result<entry_info>> search(const file& dir, const name16* name, const short_name* sn) {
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
  task<result<entry_info>> find(const file& dir, std::string_view name) {
    name16 want;
    if (!to_utf16(name, want) || want.size == 0 || name == "." || name == "..")
      co_return std::unexpected(error::invalid_name);
    co_return co_await search(dir, &want, nullptr);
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

  // Splits `path` into its directory (resolved into `dir`) and its last component.
  task<result<void>> walk_to_parent(std::string_view path, file& dir, std::string_view& leaf) {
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

  // Makes the entries for `name` in `dir` (long-name slots and the short one).
  task<result<entry_info>> create_entry(const file& dir, std::string_view name,
                                        std::uint8_t attributes, std::uint32_t cluster) {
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
    for (;;) {
      slot_pos p;
      std::uint64_t m = 0;
      const step st = dir_step(c, p, m);
      if (st == step::miss) {
        if (auto r = co_await load(m, kind::fat); !r)
          co_return std::unexpected(r.error());
        continue;
      }
      if (st == step::corrupt)
        co_return std::unexpected(error::corrupt);
      if (st == step::end)
        co_return std::unexpected(error::no_space); // a full fixed root
      if (st == step::eoc) {
        auto a = co_await allocate(c.cluster, true);
        if (!a)
          co_return std::unexpected(a.error());
        c.cluster = *a;
        p = slot_at(c);
      }
      const std::byte* s = fast(p.lba, kind::dir, access::read);
      if (s == nullptr) {
        auto r = co_await sector(p.lba, kind::dir, access::read);
        if (!r)
          co_return std::unexpected(r.error());
        s = *r;
      }
      const auto first = std::to_integer<std::uint8_t>(s[p.offset]);
      if (first == 0x00 || first == 0xe5) {
        e.slots[run++] = p;
        if (run == total)
          break;
      } else {
        run = 0;
      }
    }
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

  task<result<void>> write_fsinfo() {
    // Cleared first: the sector call may evict, and an eviction may sync, which must not
    // come back here.
    fsinfo_dirty_ = false;
    auto s = co_await sector(l_.fsinfo_sector, kind::boot, access::write);
    if (!s)
      co_return std::unexpected(s.error());
    store_le32(*s + 488, free_count_);
    store_le32(*s + 492, l_.valid_cluster(next_free_) ? next_free_ : 0xffffffffu);
    // Written now, with the FAT group (a boot-kind sector is in no group of its own).
    for (std::size_t i = 0; i < CacheSectors; ++i)
      if (cache_[i].valid && cache_[i].lba == l_.fsinfo_sector && cache_[i].dirty)
        if (auto r = co_await write_back(i); !r)
          co_return r;
    co_return result<void>{};
  }

  D* dev_ = nullptr;
  std::span<std::byte> mem_{};
  std::uint32_t ss_ = 512;
  layout l_{};
  std::array<cache_entry, CacheSectors> cache_{};
  std::uint64_t clock_ = 0;
  bool ro_ = false, was_dirty_ = false, set_dirty_flag_ = false, needs_repair_ = false;
  bool fsinfo_dirty_ = false, need_flush_ = false;
  std::uint32_t free_count_ = 0xffffffffu, next_free_ = 2, alloc_tried_ = 0;
  std::uint16_t date_ = (1 << 5) | 1, time_ = 0;
  volume_stats stats_{};
};

} // namespace vtr::fat
