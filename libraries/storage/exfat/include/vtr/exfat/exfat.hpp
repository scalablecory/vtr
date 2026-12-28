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
// Order of writes, and what power loss leaves (exFAT has no journal; README "Crash consistency"):
// dirty sectors are written in three groups, each followed by a device flush: file data and the
// sectors of clusters allocated since the last sync, then the allocation bitmap and the FAT, then
// directory sectors. Two or more whole neighbouring sectors of file data go straight between the
// device and the caller's buffer, so written data can reach the device before a sync, but no
// metadata before its data. A dirty bitmap, FAT or directory sector evicted from the cache makes a
// full sync. remove(), a shrinking truncate() and rename() make their directory change durable (a
// sync) before the clusters are freed or the old name deleted. A directory that grows gets a new
// copy of its entry set (durable before the old one is deleted), so a torn sector never loses the
// directory. While mounted for writing, VolumeDirty is set in the main boot sector (written and
// flushed at mount) and cleared by unmount().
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
//
// The bodies are in detail/: exfat_impl.hpp (the boot sector, mount, sync, paths and file
// operations), exfat_table_impl.hpp (the sector cache, the boot region, the FAT, the
// bitmap, allocation and chains) with bitmap.hpp (the search in one bitmap sector),
// exfat_dir_impl.hpp (writes and entry sets) and scan.hpp (the directory scans).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/block/flush_state.hpp>
#include <vtr/block/sector_cache.hpp>
#include <vtr/block/sector_run.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exfat/detail/bitmap.hpp>
#include <vtr/exfat/error.hpp> // IWYU pragma: export
#include <vtr/exfat/name.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::exfat {

namespace attr {
inline constexpr std::uint16_t read_only = 0x01, hidden = 0x02, system = 0x04, directory = 0x10,
                               archive = 0x20;
}
// Entry types (6.2, 7).
namespace entry_type {
inline constexpr std::uint8_t end = 0x00, bitmap = 0x81, upcase = 0x82, label = 0x83, file = 0x85,
                              guid = 0xa0, stream = 0xc0, name = 0xc1;
inline constexpr std::uint8_t in_use = 0x80, secondary = 0x40, benign = 0x20; // 6.2.1
// An entry in use that is a critical primary (6.2.1: TypeCategory and TypeImportance 0).
constexpr bool critical_primary(std::uint8_t type) noexcept { return (type & 0xe0) == in_use; }
// One this library does not know (8.2: in the root it makes the volume invalid).
constexpr bool unknown_critical(std::uint8_t type) noexcept {
  return critical_primary(type) && type != bitmap && type != upcase && type != label &&
         type != file;
}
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
  bool from_backup = false; // the main boot region is not usable: mounted from the backup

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
                                           std::uint64_t device_blocks) noexcept;

// Where a 32-byte directory entry is.
struct slot_pos {
  std::uint64_t lba = 0;
  std::uint32_t offset = 0;
};

// Where the entries of a set are, the file entry first. They follow one another in the directory,
// so three sectors hold the longest set.
class set_places {
public:
  constexpr slot_pos operator[](std::size_t entry) const noexcept {
    const std::uint32_t at = first_ + 32 * static_cast<std::uint32_t>(entry);
    return {sectors_[at >> shift_], at & ((1u << shift_) - 1)};
  }
  // Says where entry `entry` is, the one behind the last one said or 0, in a sector of
  // 1 << `sector_shift` bytes.
  constexpr void put(std::size_t entry, slot_pos at, std::uint32_t sector_shift) noexcept {
    if (entry == 0) {
      first_ = static_cast<std::uint16_t>(at.offset);
      shift_ = static_cast<std::uint8_t>(sector_shift);
    }
    sectors_[(first_ + 32 * entry) >> shift_] = at.lba;
  }

private:
  std::array<std::uint64_t, 3> sectors_{};
  std::uint16_t first_ = 0; // the first entry's offset in the first of them
  std::uint8_t shift_ = 9;
};

// A file or directory as its entry set says, all but the name.
struct entry_record {
  std::uint16_t attributes = 0;
  // Only on a volume of mount_from_copies(): a sector of its directory before this entry is lost,
  // or one of a directory above. The directory may have ended there, and what lies behind the end
  // was deleted, by whoever wrote on the volume: **the bytes can be those of another file.**
  bool may_be_deleted = false;
  std::uint32_t first_cluster = 0;
  std::uint64_t size = 0;  // DataLength
  std::uint64_t valid = 0; // ValidDataLength
  bool contiguous = false; // NoFatChain
  bool hash_ok = true;     // NameHash matches the up-cased name (a hint; lookups compare names)
  std::uint32_t create_time = 0, modify_time = 0;
  set_places slots;
  std::uint8_t slot_count = 0;
  [[nodiscard]] bool is_dir() const noexcept { return attributes & attr::directory; }
};

// A file or directory as found or listed.
struct entry_info : entry_record {
  std::array<char, max_name_bytes> name{}; // UTF-8
  std::size_t name_size = 0;
  [[nodiscard]] std::string_view name_view() const noexcept { return {name.data(), name_size}; }
};

// A file or directory to read, write or list.
struct file {
  std::uint32_t first_cluster = 0;
  std::uint32_t clusters = 0; // allocated (at most the cluster count + 1: past it is corrupt)
  std::uint64_t size = 0, valid = 0;
  std::uint16_t attributes = 0;
  bool contiguous = false;
  bool root = false;           // the root directory (no entry set; size from its chain)
  bool system = false;         // the bitmap or the up-case table (no entry set)
  bool writable = true;        // open_mode::write, and the entry has no attr::read_only
  bool may_be_deleted = false; // as entry_record says it
  std::uint32_t create_time = 0;
  set_places slots;
  std::uint8_t slot_count = 0;
  std::uint16_t mount = 0; // which mount of its volume it belongs to: no other takes it
  // The cluster at `cached_index` of a chain (0 if none yet): sequential access walks on.
  std::uint32_t cached_index = 0, cached_cluster = 0;
  [[nodiscard]] bool is_dir() const noexcept { return root || (attributes & attr::directory); }
};

struct dir_cursor {
  file dir;                // its may_be_deleted: of each entry from here on
  std::uint64_t index = 0; // the next entry's index in the directory
  bool done = false;
  // The damaged entry sets that next() has passed over: at the end, more than 0 says that the
  // directory holds something it cannot list, which repair() (check.hpp) may bring back.
  std::uint32_t damaged = 0;
};

struct open_mode {
  bool create = false;    // create the file when it does not exist
  bool exclusive = false; // with create: fail with exists when it does
  bool truncate = false;  // cut an existing file to 0 bytes
  bool write = true;      // false: writes through this handle fail with read_only
};

// A timestamp (7.4.8): year - 1980 << 25 | month << 21 | day << 16 | hour << 11 |
// minute << 5 | second / 2. It checks nothing: volume::set_time() of a calendar_time does.
constexpr std::uint32_t timestamp(unsigned year, unsigned month, unsigned day, unsigned hour = 0,
                                  unsigned minute = 0, unsigned second = 0) noexcept {
  return ((year - 1980) << 25) | (month << 21) | (day << 16) | (hour << 11) | (minute << 5) |
         (second / 2);
}

struct mount_options {
  bool read_only = false;
  // Written into entries (create and modify). 0: what set_time() last set, or 1980-01-01 00:00.
  std::uint32_t time = 0;
};

// A date and time for set_time(). exFAT counts from 1980 to 2107, in steps of two seconds.
struct calendar_time {
  int year = 1980;
  unsigned month = 1, day = 1; // 1 to 12, 1 to 31
  unsigned hour = 0, minute = 0, second = 0;
};

struct volume_stats {
  std::uint64_t sector_reads = 0, sector_writes = 0, cache_hits = 0, evictions = 0,
                metadata_evictions = 0,        // evictions that forced a full sync
      syncs = 0, flushes = 0, conversions = 0; // contiguous files that became FAT chains
};

template <class V, bool Fix>
struct checker;

namespace detail {
// What a cached sector holds, which decides when sync() writes it.
enum class sector_kind : std::uint8_t { data, alloc, dir, boot };

// The most sectors a step needs in the cache at the same time: gather(), those of an entry set
// that begins in the last slot of a 512-byte sector. The mount's look at a system cluster
// needs three (its chain's FAT sector, the bitmap's and the bitmap's own), a cluster's bit or
// a directory entry two (a FAT sector and its own), the others one.
inline constexpr std::size_t sectors_a_step = 1 + ((max_set_entries - 1) * 32 + 511) / 512;
static_assert(sectors_a_step >= 3);
} // namespace detail

// CacheSectors: sectors the cache holds, more than a step needs at the same time; `cache`
// memory must be CacheSectors * sector size bytes, aligned to the device's buffer_alignment.
template <io::block_device D, std::size_t CacheSectors = 8>
class volume {
  static_assert(detail::sectors_a_step <= block::sectors_together &&
                    CacheSectors >= block::sectors_together,
                "a step would load its sectors in turn for ever");
  template <class V, bool Fix>
  friend struct checker;
  using kind = detail::sector_kind;
  enum class access : std::uint8_t { read, write, overwrite };
  using cache_entry = block::cached_sector<kind>;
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
  // repair() (check.hpp) has run. The same after an operation that a device error or a refused
  // frame broke off between those two sets: look here after any that failed.
  [[nodiscard]] bool needs_repair() const noexcept { return needs_repair_; }
  // Mounted from the backup boot region, so nothing is written (mount()).
  [[nodiscard]] bool reads_copy() const noexcept { return l_.from_backup; }
  // What was written since the last sync() that succeeded may be lost, and the volume cannot
  // write it again: every change and sync() fail with writes_lost until a new mount.
  [[nodiscard]] bool writes_lost() const noexcept { return flush_.lost(); }
  [[nodiscard]] const volume_stats& stats() const noexcept { return stats_; }
  // The free space, counted: each call reads the whole allocation bitmap, a bit for each cluster
  // (128 KiB on a card of 32 GB with clusters of 32 KiB), and changes nothing. `memory`, of two
  // sectors or more and aligned as the cache, is used until the call ends and takes many sectors
  // a request; without it they come one by one through the cache.
  [[gnu::noinline]] task<result<std::uint64_t>> free_bytes(std::span<std::byte> memory = {});
  [[nodiscard]] const upcase_map& upcase() const noexcept { return up_; }
  // The capital of a UTF-16 unit, by the volume's own table: two names with the same capitals are
  // one name here.
  [[nodiscard]] char16_t capital(char16_t unit) const noexcept { return up_.up(unit); }
  // The volume label (UTF-8), empty if none.
  [[nodiscard]] std::string_view label() const noexcept { return {label_.data(), label_size_}; }
  // The time written into entries from now on, also over a mount (mount_options::time).
  void set_time(std::uint32_t t) noexcept { time_ = t; }
  // False, and nothing changes, for a time that exFAT cannot write: a year before 1980, as
  // from a clock that was never set, or after 2107, or a field out of its range.
  bool set_time(const calendar_time& now) noexcept {
    if (now.year < 1980 || now.year > 2107 || now.month - 1 > 11 || now.day - 1 > 30 ||
        now.hour > 23 || now.minute > 59 || now.second > 59)
      return false;
    set_time(timestamp(static_cast<unsigned>(now.year), now.month, now.day, now.hour, now.minute,
                       now.second));
    return true;
  }
  D& device() const noexcept { return *dev_; }

  // --- mount and unmount -------------------------------------------------------------------
  // **A volume that writes never reads from a copy, and a volume that reads from a copy never
  // writes.** So mount() uses the main boot region alone. When that cannot be read, or is damaged
  // and its first sector still has exFAT's name, and the backup is that of a volume that is here,
  // it fails with reads_copy. A sector 0 without that name is not_exfat: it may be another file
  // system's or a partition table, over a device whose old exFAT backup is still there. `upcase`:
  // room for the up-case table's mappings (upcase_room entries is enough for the recommended
  // table); more mappings than room fails with unsupported.
  task<result<void>> mount(D& dev, std::span<std::byte> cache, std::span<std::uint32_t> upcase,
                           mount_options o = {}) {
    return mount_with(dev, cache, upcase, o, copy_use::never);
  }
  // Mounts to save files from a disk whose main boot region is lost: by the backup, when it is
  // needed (layout::from_backup). That can be of a volume that is no more, **so a file's bytes may
  // be another's.** Never writes: a volume that is mounted so stays read-only. For who was asked;
  // repair_from_copies() (check.hpp) mends the disk.
  //
  // A sector of a directory that cannot be read, the root's among them, is passed over, and its
  // files are out of reach: next() counts it in dir_cursor::damaged, so the list says that names
  // may be missing, and a name that is not found then fails with io, not not_found. The same when
  // the sector of the FAT that says how a directory goes on cannot be read: there is one FAT, and
  // the directory ends there. When the up-case table cannot be read, only the letters a to z are
  // found in either case.
  task<result<void>> mount_from_copies(D& dev, std::span<std::byte> cache,
                                       std::span<std::uint32_t> upcase) {
    if (dev_ == nullptr)
      pass_over_ = &volume::pass_over;
    return mount_with(dev, cache, upcase, {.read_only = true}, copy_use::read);
  }

  // Writes everything back (sync), clears VolumeDirty if its mount set it (a volume found
  // dirty stays dirty: it still needs a repair), and forgets the device. After an error
  // the volume stays mounted: call it again, or abandon(). When clearing VolumeDirty was what
  // failed, everything is safe but the disk may call the volume clean, so changes fail with
  // read_only from then on.
  task<result<void>> unmount();

  // Ends the mount and writes nothing, whatever failed before; no operation may be running.
  // What was written since the last sync() that succeeded is gone or not, as after a power
  // cut, and the next mount asks for a repair.
  void abandon() noexcept {
    dev_ = nullptr;
    flush_ = block::flush_state();
    needs_repair_ = false;
    ++mount_number_; // no handle fits any more
  }

  // After abandon(), or a mount that failed, and before the next mount, which forgets them: adds to
  // the first `count` places of `list` those sectors of the bitmap, the FAT and directories that
  // were sent to the device while no flush has succeeded since, and gives the new count. The list
  // stays in ascending order, with none twice, and what it has no room for is left out. The device
  // may show these sectors and have lost them, and the next mount and its repair believe what it
  // shows. So the next mount for writing of this volume, on the same medium, calls write_again()
  // with each, in that order, and then sync(), before anything else. After writes_lost there are
  // none: nothing that names the lost data was sent.
  std::size_t take_unsafe(std::span<std::uint64_t> list, std::size_t count) noexcept {
    return block::take_unflushed(std::span<cache_entry>(cache_), kind::boot, list, count);
  }
  // The next sync() writes what the device shows at this place, in its order: the bitmap and the
  // FAT, then the directories. Also of a volume that needs a repair. io: it cannot be read.
  [[gnu::noinline]] task<result<void>> write_again(std::uint64_t place) {
    const auto there =
        co_await sector(block::lba_at(place), block::kind_at<kind>(place), access::write);
    if (!there)
      co_return std::unexpected(there.error());
    co_return result<void>{};
  }

  // Writes every dirty sector in three groups, each followed by a device flush: data (and
  // fresh clusters), the bitmap and the FAT, directories.
  //
  // After io, call it again: the volume still has what is not safe yet and writes all of it
  // once more, data first. After writes_lost it does not have it: see writes_lost().
  [[gnu::noinline]] task<result<void>> sync();

  // Another user of the same device (a volume on another slice of the disk) had a flush fail,
  // which may have lost writes of this volume too: as if it had been this one's.
  void other_flush_failed() noexcept { (void)flush_answered(false); }

  // --- paths --------------------------------------------------------------------------------
  // The root directory as a file handle (for list()).
  [[nodiscard]] file root() const noexcept { return root_; }

  // The entry at `path` ("/a/b/c"; empty components skipped; "." and ".." fail with
  // invalid_name).
  //
  // This and every operation that looks a name up fails with corrupt, not not_found, when the
  // name's entry set is there and damaged, as a torn sector leaves it: repair() (check.hpp)
  // may bring the file back.
  task<result<entry_info>> stat(std::string_view path);

  // Opens a file or a directory. A file marked read-only opens in any mode, but a write or
  // truncate through the handle, and open_mode::truncate, fail with read_only; remove() does
  // not look at the mark.
  task<result<file>> open(std::string_view path, open_mode m = {});

  // The same for one that is there: `open(path, {.write = write})`, without the code that makes
  // and cuts files. A program that only reads links none of it.
  task<result<file>> open_existing(std::string_view path, bool write = false);

  task<result<file>> mkdir(std::string_view path);

  // Removes a file or an empty directory. The entry set's removal is made durable (a sync)
  // before its clusters are freed.
  task<result<void>> remove(std::string_view path);

  // Gives `from` the name `to` (in the same directory or another; `to` must not exist,
  // except as `from` itself under another case). The new entry set is made durable (a
  // sync) before the old one is deleted, and the deletion is synced too: a power cut
  // during the call leaves one name or both, never neither; a rename that returned is
  // durable. One that fails (io, or out_of_space thrown for a refused frame) leaves the file under
  // `from`, or with needs_repair() set, and then repair() (check.hpp), without a remount, leaves
  // one of the names.
  task<result<void>> rename(std::string_view from, std::string_view to);

  // --- directories -----------------------------------------------------------------------------
  // A handle for an entry next() listed (read-write unless the volume or the file is not).
  [[nodiscard]] file handle(const entry_info& e) const noexcept { return to_file(e); }
  [[nodiscard]] dir_cursor list(const file& dir) const noexcept {
    dir_cursor c;
    c.dir = dir;
    c.dir.cached_index = c.dir.cached_cluster = 0;
    return c;
  }
  // The next file or directory (the root's bitmap, up-case and label entries skipped, and
  // entry sets whose checksum or structure is wrong, which dir_cursor::damaged counts), or
  // not_found at the end.
  task<result<entry_info>> next(dir_cursor& c) {
    entry_info entry;
    if (auto r = co_await next(c, entry); !r)
      co_return std::unexpected(r.error());
    co_return entry;
  }
  // The same into an object of the caller's, which one entry after the other can use.
  task<result<void>> next(dir_cursor& cursor, entry_info& out);

  // --- files -------------------------------------------------------------------------------------
  // Appends up to lease.tailroom() bytes of `f` from `offset` to the lease; the count (0
  // at or past the end). Bytes past the valid data length read as zeros.
  task<std::pair<result<std::size_t>, vtr::lease>> read(file& f, std::uint64_t offset,
                                                        vtr::lease l);

  // Writes the lease's active region at `offset`, extending the file (a gap from the valid
  // data length is zero-filled). All clusters are allocated before any byte is written:
  // with no space, nothing changes. The lease comes back.
  task<std::pair<result<std::size_t>, vtr::lease>> write(file& f, std::uint64_t offset,
                                                         vtr::lease l) {
    if (f.mount != mount_number_)
      co_return std::pair{result<std::size_t>(std::unexpected(error::invalid_argument)),
                          std::move(l)};
    auto r = co_await write_bytes(f, offset, l.bytes());
    co_return std::pair{std::move(r), std::move(l)};
  }

  // Sets the size. Shrinking makes the new size durable (a sync) before the clusters past
  // it are freed; growing allocates clusters and moves the data length only (the new
  // bytes, past the valid data length, read as zeros).
  [[gnu::noinline]] task<result<void>> truncate(file& f, std::uint64_t size);

private:
  static constexpr std::uint64_t max_offset = std::uint64_t{1} << 62;
  std::byte* memory(std::size_t i) const noexcept { return mem_.data() + i * ss_; }
  static kind group(const cache_entry& e) noexcept { return e.fresh ? kind::data : e.content; }
  std::uint64_t clusters_for(std::uint64_t bytes) const noexcept {
    return (bytes >> l_.cluster_shift) + ((bytes & (l_.cluster_bytes - 1)) != 0); // cannot wrap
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
  std::byte* fast(std::uint64_t lba, kind k, access a) noexcept;

  task<result<void>> write_back(std::size_t i);

  // The cache slot for `lba`, read from the device unless `a` is overwrite (zero-filled
  // then); marked dirty for write and overwrite.
  //
  // `noinline`, here and on other coroutines of the volume and its checker, gives a call a
  // frame of its own while it runs. Clang would otherwise put one into the caller's frame for
  // each place that awaits it. They are the ones where that saves most, and none runs for
  // each cached sector (tests/frames.json holds the sizes).
  [[gnu::noinline]] task<result<std::byte*>> sector(std::uint64_t lba, kind k, access a);
  // Brings `lba` into the cache (only called when it is not there: it suspends on I/O).
  [[gnu::noinline]] task<result<void>> load(std::uint64_t lba, kind k) {
    auto s = co_await sector(lba, k, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    co_return result<void>{};
  }

  // A run: whole sectors that go between the device and the caller's buffer in one request, not
  // through the cache. Returns how many one request may move to or from the start of `buffer`,
  // from byte `pos` of `f` (sector `lba`, in `cluster`, which cluster_step() gave for `pos`):
  // what block::run_sectors allows, through neighbouring clusters of the file, which for a
  // chain is as far as the cached FAT shows them. 0 when that is fewer than two or `pos` is
  // inside a sector: the cache then moves one.
  std::uint32_t run_at(file& f, std::uint64_t pos, std::uint32_t cluster, std::uint64_t lba,
                       std::span<const std::byte> buffer, block::direction way) noexcept;

  // The slot block::slot_to_reuse chooses, ready for another sector: a dirty data one is
  // written back, and before a dirty metadata one everything is synced.
  task<result<std::size_t>> victim();
  // A sector could not be read, and a repair goes on without it: first the device shows that it is
  // the sector, and that it still answers from the same medium (drive/detail/window.hpp), by a
  // read of `lba`, which could be read before. A boot sector (0, 12) has to be this volume's too,
  // else io.
  [[gnu::noinline]] task<result<void>> answers(std::uint64_t lba);
  // Whether a boot region that was read now is of the volume that was mounted.
  [[nodiscard]] bool same_volume(const layout& now) const noexcept {
    return now.serial == l_.serial && now.volume_length == l_.volume_length &&
           now.fat_offset == l_.fat_offset && now.heap_offset == l_.heap_offset &&
           now.cluster_count == l_.cluster_count && now.root_cluster == l_.root_cluster;
  }

  // Takes the answer to a flush: afterwards all that was written is safe, or waits in the
  // cache to be written again (io), or is lost (writes_lost).
  result<void> flush_answered(bool safe) noexcept {
    if (safe) {
      flush_.succeeded(std::span<cache_entry>(cache_));
      return {};
    }
    flush_.failed(std::span<cache_entry>(cache_));
    return std::unexpected(flush_.lost() ? error::writes_lost : error::io);
  }

  // Whether a write may change the volume now.
  [[nodiscard]] result<void> may_write() const noexcept {
    if (dev_ == nullptr)
      return std::unexpected(error::invalid_argument);
    if (ro_ || closing_)
      return std::unexpected(error::read_only);
    if (flush_.lost())
      return std::unexpected(error::writes_lost);
    if (needs_repair_)
      return std::unexpected(error::needs_repair);
    return {};
  }
  // repair() finished: writes are safe, and unmount() may call the volume clean.
  void repaired() noexcept {
    needs_repair_ = false;
    set_dirty_flag_ = true;
  }
  // repair() began, or an operation left two sets for one file: no write until a repair has
  // finished, and the volume stays marked dirty.
  void require_repair() noexcept {
    needs_repair_ = true;
    set_dirty_flag_ = false;
  }
  // After a sync: what is read next comes from the device.
  void empty_cache() noexcept {
    for (cache_entry& e : cache_)
      e = {};
  }

  // --- the boot region ---------------------------------------------------------------------
  // What a mount does when only the backup boot region can be used: mount() refuses,
  // mount_from_copies() reads by it, and repair_from_copies() (check.hpp) looks further, then
  // writes the main one before anything else.
  enum class copy_use : std::uint8_t { never, read, restored };
  task<result<void>> mount_with(D& dev, std::span<std::byte> cache, std::span<std::uint32_t> upcase,
                                mount_options o, copy_use copies);
  // The boot sector at `base` (0: main, 12: backup), parsed, its region's checksum checked.
  task<result<layout>> boot_region(std::uint64_t base, std::uint64_t blocks);
  // Whether the backup may be asked when the main region failed with `why`: it cannot be read, or
  // it is damaged and has exFAT's name still. What formats or partitions a device writes sector 0,
  // and may leave an old sector 12.
  [[gnu::noinline]] task<bool> backup_counts(error why);

  // Sets VolumeFlags in the main boot sector (outside the checksum) and makes it durable.
  [[gnu::noinline]] task<result<void>> write_flags(std::uint16_t flags);

  // The bitmap, up-case and label entries of the root directory (7.1 to 7.3); a critical
  // primary of another type there fails with unsupported (8.2). In detail/scan.hpp.
  task<result<void>> read_system_entries();

  // The up-case table, decompressed into up_, its checksum checked.
  task<result<void>> load_upcase();

  // --- the FAT and the bitmap ----------------------------------------------------------------
  // Entry `n` (< cluster_count + 2) from the cache; false with `miss` the sector to load.
  bool fat_peek(std::uint32_t n, std::uint32_t& v, std::uint64_t& miss) noexcept;
  bool fat_poke(std::uint32_t n, std::uint32_t v, std::uint64_t& miss) noexcept;
  task<result<void>> fat_put(std::uint32_t n, std::uint32_t v);

  // The bitmap byte holding cluster `c`'s bit: its sector (from the cache) and offset.
  step bit_locate(std::uint32_t c, std::uint64_t& lba, std::uint32_t& off,
                  std::uint64_t& miss) noexcept;
  // Cluster `c`'s bit: ok with `used` set, miss, or corrupt.
  step bit_peek(std::uint32_t c, bool& used, std::uint64_t& miss) noexcept;
  step bit_poke(std::uint32_t c, bool used, std::uint64_t& miss) noexcept;
  task<result<void>> bit_put(std::uint32_t c, bool used);

  // Whether every cluster of the bitmap, the up-case table and the root directory has its
  // bit set.
  task<result<bool>> system_clusters_allocated();

  // Takes cluster `c` if it is free: ok, taken (in use), miss, corrupt.
  step take_step(std::uint32_t c, std::uint64_t& miss) noexcept;
  // One allocation from the cache: the next free cluster from the hint, marked in use. A
  // miss keeps the scan's progress (next_free_, alloc_tried_) for the retry.
  step alloc_step(std::uint32_t& out, std::uint64_t& miss) noexcept;

  // Grows `f` to `need` clusters: the next consecutive cluster when it is free (the file
  // stays without a chain), else any free one (a contiguous file becomes a FAT chain).
  // New clusters are zeroed when asked (their sectors then go out with the data, before
  // the bitmap names them). On failure the clusters this call took are given back.
  [[gnu::noinline]] task<result<void>> grow(file& f, std::uint32_t need, bool zero);
  task<result<void>> extend(file& f, std::uint32_t need, bool zero);

  // Writes a contiguous file's clusters as a chain in the FAT: the next one is not behind them.
  task<result<void>> to_chain(file& f);
  // Links the taken cluster `c` after `f`'s last and counts it: ok, miss, corrupt.
  step attach_step(file& f, std::uint32_t c, std::uint64_t& miss) noexcept;

  // Frees `f`'s clusters from chain index `keep` on (a chain is ended at keep - 1), and
  // leaves `f` with `keep` clusters.
  task<result<void>> release_tail(file& f, std::uint32_t keep);

  // The cluster at chain index `index` (< f.clusters) of `f`: arithmetic for a contiguous
  // file, else walking the FAT from its cached position. Progress is kept in f across
  // misses.
  step cluster_step(file& f, std::uint32_t index, std::uint32_t& out, std::uint64_t& miss) noexcept;

  // Clusters in the FAT chain from `first` (bounded: a loop is corrupt).
  task<result<std::uint32_t>> chain_length(std::uint32_t first);
  // Whether the chain from `first` is `count` consecutive clusters (true) or another
  // valid chain of at least that many (false); corrupt if it breaks first.
  task<result<bool>> chain_is_run(std::uint32_t first, std::uint32_t count);

  // write()'s work on the lease's bytes, which are lent to the device and not changed.
  task<result<std::size_t>> write_bytes(file& f, std::uint64_t offset, std::span<std::byte> data);

  // --- entry sets ------------------------------------------------------------------------------
  struct new_entry {
    std::uint16_t attributes = 0;
    std::uint32_t first_cluster = 0;
    std::uint64_t size = 0, valid = 0;
    bool contiguous = false;
    bool new_directory = false; // create_entry() gives it a zeroed cluster
    bool keep_times = false;
    std::uint32_t create_time = 0, modify_time = 0;
  };

  file to_file(const entry_record& e) const noexcept;

  // Brings every sector of the set at `slots` into the cache and copies its bytes.
  task<result<void>> gather(const set_places& slots, std::uint8_t count, set_bytes& buf);
  // Writes entries [from, to) of `buf` to their slots in the cache: all, or, when it fails or a
  // frame is refused, none.
  task<result<void>> put_entries(const set_places& slots, std::uint8_t from, std::uint8_t to,
                                 const set_bytes& buf);
  // The first sector of the slots [from, to) that is not cached; 0 with all of them there.
  std::uint64_t not_cached(const set_places& slots, std::uint8_t from, std::uint8_t to) noexcept;

  // Puts the sizes, the first cluster and NoFatChain of `from` (a file or an entry_record) into a
  // stream entry.
  template <class From>
  static void fill_stream(std::byte* stream, const From& from) noexcept;

  // Writes a file's sizes, first cluster, NoFatChain, attributes and modify time into its
  // set (the file and stream entries; the checksum covers the whole set).
  [[gnu::noinline]] task<result<void>> update_entry(file& f);

  // Marks every entry of the set at `slots` not in use, in the cache: all of them or none.
  task<result<void>> delete_set(const set_places& slots, std::uint8_t count);
  // The same for a set whose sectors are all cached.
  void clear_in_use(const set_places& slots, std::uint8_t count) noexcept;

  // A second set for a file that has one, just put in the cache. Until drop_first() has succeeded,
  // leaving its scope (an error, a refused frame) takes it back while it is in the cache alone.
  // Once the device may have it, needs_repair() is set instead: with two sets, removing one name
  // would free the clusters of the other, and a file that grew between the syncs would leave two
  // lengths, which a repair cannot tell apart.
  struct second_set {
    volume* of; // null: settled
    const set_places& slots;
    std::uint8_t count;
    bool tried = false; // a sync began to write it
    ~second_set();
  };
  // Makes `second` durable (a sync), deletes the set at `slots`, and syncs again.
  task<result<void>> drop_first(const set_places& slots, std::uint8_t count, second_set& second);

  // The next entry of the directory from the cache: ok (`p` set, the cursor moved on); eoc
  // (the end of the directory's clusters); miss (the FAT sector `miss`; the cursor did not
  // move); corrupt.
  step dir_step(dir_cursor& c, slot_pos& p, std::uint64_t& miss) noexcept;

  // A directory scan's state between entries: the set being assembled.
  struct scan_state {
    explicit scan_state(entry_record& into, std::string_view name = {}) noexcept
        : e(into), wanted(name), wanted_units(utf16_size(name)) {}
    entry_record& e; // the caller's, so that no step copies it
    set_bytes buf{};
    std::uint8_t count = 0, total = 0, broken_n = 0;
    // For a lookup: only a set of this name (in any spelling) is returned. The others are dropped
    // at the first entry that differs, unchecked, so what is counted below is not complete.
    std::string_view wanted;
    std::size_t wanted_units;
    utf16_reader spelled{{}}; // what of `wanted` the entries of this set have not been held against
    // For a lookup: a whole set of the wanted name was met that finish_set() refused.
    bool wanted_broken = false;
    std::uint8_t benign_left = 0;            // secondaries left in a benign primary's set (6.3.2)
    std::uint32_t bad_sets = 0, orphans = 0; // for the checker
    bool passed_over = false;                // a sector that load_or_pass() gave up
    // After that: what was read of a set is worth nothing without the rest.
    void pass_over() noexcept {
      count = benign_left = 0;
      ++bad_sets;
      passed_over = true;
    }
    // 8.2: a directory but the root holds no critical primary entry other than a file. The
    // checker clears in_root for a subdirectory; each such entry is counted in misplaced and
    // (with stop_on_broken) returned as step::broken for repair to delete. The root's are
    // the mount's to judge.
    bool in_root = true;
    std::uint32_t misplaced = 0;
    // For repair: scan_step stops at each broken set or orphan (step::broken, its entries in
    // e.slots[0, broken_n)). orphan() is the one answer for check() and repair(): false for
    // a benign primary's secondary (kept, 8.2), true for one of no set (counted, deleted).
    bool stop_on_broken = false;
    bool orphan() noexcept { return benign_left != 0 ? (--benign_left, false) : (++orphans, true); }
  };

  // The set in s.buf (s.total entries): checked, decoded into s.e (detail/scan.hpp).
  bool finish_set(scan_state& s) const noexcept;
  // The NameHash that the name in a checked set should have, and that name in UTF-8: its size.
  std::uint16_t hash_of(const set_bytes& set) const noexcept;
  static std::size_t name_of(const set_bytes& set, std::span<char> out) noexcept;

  // Whether the set in s.buf can be the wanted one, by its last entry: the stream entry's
  // name length, or the characters of a name entry. (detail/scan.hpp)
  bool may_be_wanted(scan_state& s) const noexcept;

  // Scans on from the cursor through cached sectors to the next valid file entry set: ok
  // (in s.e), end (the end marker or the directory's end), miss (sector `miss` of kind `mk`
  // is needed; the cursor stays at the entry that needs it), corrupt. Broken sets and
  // secondary entries outside a set are skipped (counted in s). In detail/scan.hpp.
  step scan_step(dir_cursor& c, scan_state& s, std::uint64_t& miss, kind& mk) noexcept;

  // load(), for a directory's scan. On a volume that was mounted to save files, a sector of the
  // directory that cannot be read is passed over: the cursor moves behind it, and the answer is
  // false. The scan then drops the set that it was in. Behind a sector of the FAT that cannot be
  // read (kind::alloc) nobody knows how the directory goes on, and it ends.
  [[gnu::noinline]] task<result<bool>> load_or_pass(dir_cursor& c, std::uint64_t lba, kind k);
  // Moves the cursor behind the sector, when the device still answers from the same medium.
  task<result<void>> pass_over(dir_cursor& c, kind of);

  // What a search is for: a name in any spelling, or without one any set at all.
  struct wanted {
    std::string_view name{};
    entry_info* named = nullptr; // the object for the entry, when its name is asked for too
    // For locate(): takes the parent of `dir` (the root for the root); and the first cluster of a
    // directory that the path may not go through (invalid_argument: it would move into itself).
    file* up = nullptr;
    std::uint32_t forbid = 0;
    std::uint32_t damaged = 0; // the answer without a name: the broken sets passed over
  };
  // The first such set in `dir`, in `out`; not_found if none, or corrupt when a broken set has
  // the name.
  [[gnu::noinline]] task<result<void>> search(const file& dir, wanted& what, entry_record& out);

  task<result<bool>> dir_is_empty(const file& dir);

  // The entry at `path`, with its directory `dir`, also when it is not_found. what.name becomes
  // its name there. That is empty after a success for the root, which has no entry, and after a
  // failure when there is no such directory.
  [[gnu::noinline]] task<result<void>> locate(std::string_view path, file& dir, wanted& what,
                                              entry_record& out);

  // A run of `total` free entries in `dir`, not crossing a sector boundary when the set
  // fits in one sector: true with `slots` set. When the directory has none, it grows by a
  // cluster if `may_grow` (grow_dir()), else false. A run that takes the end mark
  // leaves one behind itself: a cut can have left sets there, which a moved end would show.
  [[gnu::noinline]] task<result<bool>> free_run(const file& dir, const file* up, std::uint8_t total,
                                                set_places& slots, bool may_grow);

  // Makes the entry at `p`, past the directory's end, an end mark, durable (a sync) before
  // anything is written before it.
  task<result<void>> end_at(slot_pos p);

  // Grows directory `d` by a zeroed cluster, and its set takes the new length. Updated in
  // place, a torn sector would invalidate the set and with it the directory and everything
  // below; so the set is copied with the new length into free entries of `up` (its parent),
  // found before the cluster is taken, the copy made durable (a sync), then the old set deleted
  // (another sync). A cut leaves the old length (the new cluster's entries unseen), the new one,
  // or both (two sets naming the directory: the duplicate the checker reports). When `up` has no
  // free run without growing (and is not the root), the set is updated in place.
  task<result<void>> grow_dir(file& d, const file* up);

  // Makes the entry set for `name` in `dir` (whose parent is `up`; null for the root), and says
  // in `out` what and where it is. `entry` gets the cluster of a new directory.
  [[gnu::noinline]] task<result<void>> create_entry(const file& dir, const file* up,
                                                    std::string_view name, new_entry& entry,
                                                    entry_record& out);
  // Its parts: a new directory's first cluster, zeroed, for `entry`; and the bytes of the set `out`
  // for `name`, put into its slots.
  [[gnu::noinline]] task<result<void>> take_directory(new_entry& entry);
  [[gnu::noinline]] task<result<void>> put_set(std::string_view name, const entry_record& out);

  D* dev_ = nullptr;
  std::span<std::byte> mem_{};
  std::uint32_t ss_ = 512;
  block::transfer_limits limits_{}; // of one request, from the device's geometry
  layout l_{};
  file root_{}, bm_{}, upf_{};
  upcase_map up_{};
  std::uint32_t up_sum_ = 0;
  std::array<char, 33> label_{};
  std::size_t label_size_ = 0;
  std::array<cache_entry, CacheSectors> cache_{};
  std::uint64_t clock_ = 0;
  bool ro_ = false, was_dirty_ = false, set_dirty_flag_ = false, needs_repair_ = false;
  // VolumeDirty on the disk itself, which is set whenever the volume takes writes: set and
  // flushed since the mount; and, after unmount() began to clear it, perhaps clear.
  bool marked_dirty_ = false, closing_ = false;
  block::flush_state flush_{};     // of what was written since the last flush that succeeded
  std::uint16_t mount_number_ = 1; // file::mount of this mount's handles; it wraps
  std::uint32_t next_free_ = 2, alloc_tried_ = 0;
  std::uint32_t time_ = timestamp(1980, 1, 1);
  volume_stats stats_{};
  // Null but on a volume of mount_from_copies(), so that a program without that call does not link
  // what it does.
  task<result<void>> (volume::*pass_over_)(dir_cursor&, kind) = nullptr;
};

} // namespace vtr::exfat

#include <vtr/exfat/detail/scan.hpp> // volume's directory scan

#include <vtr/exfat/detail/exfat_dir_impl.hpp>   // IWYU pragma: export
#include <vtr/exfat/detail/exfat_impl.hpp>       // IWYU pragma: export
#include <vtr/exfat/detail/exfat_table_impl.hpp> // IWYU pragma: export
