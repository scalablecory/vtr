// FAT12, FAT16 and FAT32 file systems with long file names (Microsoft FAT specification,
// 2005-08-30), read and write, over any io::block_device (decision 0051).
//
// A volume<D, CacheSectors> mounts a block device (a whole disk or a partition through
// block::slice), keeps a fixed sector cache in caller memory, and offers path-based
// operations as coroutines: open (create, truncate, exclusive), read, write (extending,
// with holes zero-filled), truncate, remove (files and empty directories), rename, mkdir, stat,
// directory listing, sync and unmount. Names are UTF-8 in the API, stored as long names
// (UTF-16) with a generated 8.3 short name, or as a short name alone when the name is one.
//
// Order of writes, and what power loss leaves (FAT has no journal: README "Crash
// consistency"): dirty sectors are written in four groups, each followed by a device
// flush: file data and the sectors of clusters allocated since the last sync, then the
// first FAT and FSInfo, then the other copies of the FAT, then directory sectors. A dirty FAT
// or directory sector evicted from the cache makes a full sync. remove() and a shrinking
// truncate() make the directory change durable (a sync) before the clusters are freed, so a
// cluster is never referenced by an old entry and a new file at once.
//
// A sector that the device cannot read, as many cannot after a power cut tore it: the FAT has a
// second copy, and sector 0 of FAT32 a backup. A volume that writes never reads from a copy, and
// a volume that reads from a copy never writes. mount() never uses one: it fails with reads_copy
// when only the backup says what is here. With a lost sector of the FAT it opens a volume that
// takes no writes (read-only, or in need of a repair): a file whose place only the second FAT
// says fails with reads_copy, because that may be older, and every other file is read as always.
// While a volume takes writes a read that fails is io. mount_from_copies() is another call: it
// takes the copies for what they are, and never writes.
//
// A torn write can mix a cluster's number from the old and the new one, so a number is only
// written into an entry that claims nothing: one of size 0, whatever it names, or a deleted
// one. A sync writes an entry that got its first cluster with the size 0 first, then with its
// size (the directory sectors twice, a flush after each); truncate() to 0 makes the size
// durable before it takes the cluster's number away; mkdir() puts the number into the slot
// before the name; and a create in a slot whose deleted entry names a cluster clears that
// first. The last two make a sync of their own. rename() makes three: the new entry in a deleted
// slot, the one byte that makes it count, and the old entry's. Between the last two the file has
// two names: the one case in which two entries claim one cluster.
//
// While mounted for writing, the volume's dirty flag (FAT16, FAT32) is set on disk and
// cleared by unmount().
//
// Ownership: the volume owns its cache memory (the caller's span, which must outlive it)
// and lends sectors to the device one request at a time, awaiting each; operations are
// not cancellable and must each run to completion before the volume is destroyed. File data
// moves between the device and the caller's leases, two or more whole neighbouring sectors
// in one request, and the rest through the cache. A file handle is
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
//
// The bodies are in detail/: fat_impl.hpp (the boot sector, mount, sync, paths and file
// operations), fat_rename_impl.hpp, fat_table_impl.hpp (the sector cache, the dirty flag, the
// FAT and chains) and fat_dir_impl.hpp (writes, directory entries and FSInfo).
#pragma once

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
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/fat/error.hpp> // IWYU pragma: export
#include <vtr/fat/name.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::fat {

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
  bool mirrored = true;     // FAT32 ExtFlags bit 7 clear: every copy is written
  bool from_backup = false; // FAT32: sector 0 cannot be read, and this is what its copy says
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
  [[nodiscard]] std::uint32_t entry_bits() const noexcept { // of the FAT
    return type == fat_type::fat12 ? 12 : type == fat_type::fat16 ? 16 : 32;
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
                                           std::uint64_t device_blocks) noexcept;

// A directory's limit (spec section 6): 2 MB. A longer one is read up to here, then `corrupt`.
inline constexpr std::uint32_t max_dir_entries = 65536;

// Where a 32-byte directory slot is.
struct slot_pos {
  std::uint64_t lba = 0;
  std::uint32_t offset = 0;
};

// A directory entry without its long name, which is most of its bytes: what the volume's own
// steps hand on.
struct entry_record {
  short_name sname{};
  std::uint8_t attributes = 0;
  std::uint8_t nt_flags = 0;
  // Only on a volume of mount_from_copies(): a sector of its directory before this entry is lost,
  // or one of a directory above. The directory may have ended there, and what lies behind the end
  // was deleted, by whoever wrote on the volume: **the bytes can be those of another file.**
  bool may_be_deleted = false;
  std::uint32_t size = 0;
  std::uint32_t first_cluster = 0;
  std::uint16_t write_date = 0, write_time = 0;
  bool has_long_name = false;
  // Its slots: the long-name ones in order, then the short one (last).
  std::uint8_t slot_count = 0;
  std::array<slot_pos, 21> slots{};
  [[nodiscard]] bool is_dir() const noexcept { return attributes & attr::directory; }
  [[nodiscard]] slot_pos where() const noexcept { return slots[slot_count - 1]; }
};

// A directory entry as listed or found.
struct entry_info : entry_record {
  std::array<char, max_name_bytes> name{}; // UTF-8 (the long name, else the short one)
  std::size_t name_size = 0;
  [[nodiscard]] std::string_view name_view() const noexcept { return {name.data(), name_size}; }
};

// A directory to iterate (dir_cursor) or a file to read and write (file).
struct file {
  std::uint32_t first_cluster = 0;
  std::uint32_t size = 0;
  std::uint8_t attributes = 0;
  slot_pos entry{}; // its short entry; lba 0 for the root directory
  bool root = false;
  bool writable = true;        // open_mode::write, and the entry is not marked read-only
  std::uint16_t mount = 0;     // which mount of its volume it belongs to: no other takes it
  bool may_be_deleted = false; // as entry_record says it
  // The cluster at `cached_index` of the chain (0 if none yet): sequential access walks
  // on from it.
  std::uint32_t cached_index = 0, cached_cluster = 0;
  [[nodiscard]] bool is_dir() const noexcept { return root || (attributes & attr::directory); }
};

struct dir_cursor {
  std::uint32_t first_cluster = 0; // 0 with fixed_root: the FAT12/16 root directory
  bool fixed_root = false;
  std::uint16_t mount = 0;   // of the handle it was made from
  std::uint32_t cluster = 0; // current cluster (chains)
  std::uint64_t index = 0;   // next slot's index in the directory
  bool done = false;
  bool of_file = false;        // list() was given a file, no directory: next() fails with not_dir
  bool may_be_deleted = false; // of each entry from here on (entry_record)
  // The lost sectors that next() has passed over, on a volume of mount_from_copies(): at the end,
  // more than 0 says that names may be missing.
  std::uint32_t damaged = 0;
};

struct open_mode {
  bool create = false;    // create the file when it does not exist
  bool exclusive = false; // with create: fail with exists when it does
  bool truncate = false;  // cut an existing file to 0 bytes
  bool write = true;      // false: writes through this handle fail with read_only
};

struct mount_options {
  bool read_only = false;
  // Date and time written into entries, as volume::set_time() takes them. A date of 0: what
  // set_time() last set, or 1980-01-01 00:00.
  std::uint16_t date = 0, time = 0;
};

// A date and time for set_time(). FAT counts from 1980 to 2107, in steps of two seconds.
struct calendar_time {
  int year = 1980;
  unsigned month = 1, day = 1; // 1 to 12, 1 to 31
  unsigned hour = 0, minute = 0, second = 0;
};

struct volume_stats {
  std::uint64_t sector_reads = 0, sector_writes = 0, cache_hits = 0, evictions = 0,
                metadata_evictions = 0, // evictions that forced a full sync
      syncs = 0, flushes = 0;
};

// What a checker (check.hpp) does: check(), the look of a repair at the second FAT, repair(),
// repair_from_copies(), or repair() with options.
enum class check_job : std::uint8_t { check, prove, repair, restore, settle };
template <class V, check_job Job>
struct checker;

namespace detail {
// What a cached sector holds, which decides when sync() writes it.
enum class sector_kind : std::uint8_t { data, fat, dir, boot };

// The most sectors a step (a *_step function, fat_peek or fat_poke) needs in the cache at the
// same time: an allocation, the FAT entries of the chain's last cluster and of the new one,
// each across two sectors on FAT12. A directory step needs three at most (such an entry and
// the directory's sector), the others one entry's. A FAT sector's copies need no slots.
inline constexpr std::size_t sectors_a_step = 4;

// Where FAT32's copy of the boot sector is. Sector 0 says it too (BPB_BkBootSec), but not when it
// cannot be read, and the specification recommends no other place.
inline constexpr std::uint32_t backup_boot_sector = 6;
// FSInfo's signatures (spec section 5), at bytes 0, 484 and 508.
inline constexpr std::uint32_t fsinfo_lead = 0x41615252, fsinfo_struct = 0x61417272,
                               fsinfo_trail = 0xaa550000;

// Tells sectors apart that should be the same: 64-bit FNV-1a.
inline std::uint64_t hash(std::span<const std::byte> sector) noexcept {
  std::uint64_t h = 0xcbf29ce484222325ull;
  for (const std::byte b : sector)
    h = (h ^ std::to_integer<std::uint64_t>(b)) * 0x100000001b3ull;
  return h;
}
} // namespace detail

// CacheSectors: sectors the cache holds, at least the most a step needs at the same time;
// `cache` memory must be CacheSectors * sector size bytes, aligned to the device's
// buffer_alignment.
// Letters: which letters of a name are alike, all_letters or ascii_letters (name.hpp).
template <io::block_device D, std::size_t CacheSectors = 8, class Letters = ascii_letters>
class volume {
  static_assert(detail::sectors_a_step <= block::sectors_together &&
                    CacheSectors >= block::sectors_together,
                "a step would load its sectors in turn for ever");
  template <class V, check_job Job>
  friend struct checker;
  using kind = detail::sector_kind;
  enum class access : std::uint8_t { read, write, overwrite };
  using cache_entry = block::cached_sector<kind>;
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
  // Since the mount something was wanted that only a copy says, and after mount_from_copies() was
  // given: the device cannot read the first one. geometry().from_backup says that it is sector 0.
  [[nodiscard]] bool reads_copy() const noexcept { return met_copy_; }
  // What was written since the last sync() that succeeded may be lost, and the volume cannot
  // write it again: every change and sync() fail with writes_lost until a new mount.
  [[nodiscard]] bool writes_lost() const noexcept { return flush_.lost(); }
  [[nodiscard]] const volume_stats& stats() const noexcept { return stats_; }
  // The capital of a UTF-16 unit: two names with the same capitals are one name here.
  [[nodiscard]] static constexpr char16_t capital(char16_t unit) noexcept {
    return Letters::capital(unit);
  }
  // Free clusters, when known (FSInfo at mount, kept up to date): 0xFFFFFFFF if unknown.
  [[nodiscard]] std::uint32_t free_hint() const noexcept { return free_count_; }
  // The free space, counted: other systems leave FSInfo's number wrong. The first call after a
  // mount or a repair reads the whole FAT, later ones nothing. `memory`, of two sectors or more
  // and aligned as the cache, is used until the call ends and takes many sectors a request;
  // without it they come one by one through the cache.
  [[gnu::noinline]] task<result<std::uint64_t>> free_bytes(std::span<std::byte> memory = {});
  // The date and time that entries made or changed from now on get, also over a mount (the
  // composition sets them from its clock). Encoded as spec 4.4 says: date = (year - 1980) << 9
  // | month << 5 | day, time = hour << 11 | minute << 5 | second / 2.
  void set_time(std::uint16_t date, std::uint16_t time) noexcept {
    date_ = date;
    time_ = time;
  }
  // False, and nothing changes, for a time that FAT cannot write: a year before 1980, as from
  // a clock that was never set, or after 2107, or a field out of its range.
  bool set_time(const calendar_time& now) noexcept {
    if (now.year < 1980 || now.year > 2107 || now.month - 1 > 11 || now.day - 1 > 30 ||
        now.hour > 23 || now.minute > 59 || now.second > 59)
      return false;
    set_time(static_cast<std::uint16_t>(static_cast<unsigned>(now.year - 1980) << 9 |
                                        now.month << 5 | now.day),
             static_cast<std::uint16_t>(now.hour << 11 | now.minute << 5 | now.second / 2));
    return true;
  }
  D& device() const noexcept { return *dev_; }

  // --- mount and unmount -------------------------------------------------------------------
  task<result<void>> mount(D& dev, std::span<std::byte> cache, mount_options o = {}) {
    return mount_with(dev, cache, o, nullptr);
  }
  // Mounts to save files from a disk that has lost sector 0 or sectors of the FAT: what cannot be
  // read is taken from its copy, which can be older, or of a volume that is no more. **So a file's
  // bytes may be another's.** Never writes: a volume that is mounted so stays read-only. For who
  // was asked; repair_from_copies() (check.hpp) mends the disk.
  //
  // A sector of a directory has no copy. One that cannot be read is passed over, and its files are
  // out of reach: next() counts it in dir_cursor::damaged, so the list says that names may be
  // missing, and a name that is not found then fails with io, not not_found. A file that lost
  // only its long name there has its short one. When both FATs have lost where a directory goes
  // on, it ends there, as if that were such a sector.
  task<result<void>> mount_from_copies(D& dev, std::span<std::byte> cache) {
    return mount_with(dev, cache, {.read_only = true}, &volume::second_copy);
  }

  // Writes everything back (sync), clears the dirty flag its mount set (a volume found
  // dirty stays dirty: it still needs a repair), and forgets the device. After an error
  // the volume stays mounted: call it again, or abandon(). When clearing the flag was what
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
  // the first `count` places of `list` those sectors of the FAT and of directories that were sent
  // to the device while no flush has succeeded since, and gives the new count. The list stays in
  // ascending order, with none twice, and what it has no room for is left out. The device may show
  // these sectors and have lost them, and the next mount and its repair believe what it shows. So
  // the next mount for writing of this volume, on the same medium, calls write_again() with each,
  // in that order, and then sync(), before anything else. After writes_lost there are none: nothing
  // that names the lost data was sent.
  std::size_t take_unsafe(std::span<std::uint64_t> list, std::size_t count) noexcept {
    return block::take_unflushed(std::span<cache_entry>(cache_), kind::boot, list, count);
  }
  // The next sync() writes what the device shows at this place, in its order: the first FAT, the
  // others, the directories. Also of a volume that needs a repair. io: it cannot be read.
  [[gnu::noinline]] task<result<void>> write_again(std::uint64_t place) {
    const auto there =
        co_await sector(block::lba_at(place), block::kind_at<kind>(place), access::write);
    if (!there)
      co_return std::unexpected(there.error());
    co_return result<void>{};
  }

  // Writes every dirty sector in three groups, each followed by a device flush: data (and
  // fresh clusters), the FATs and FSInfo, directories, which go out twice when a file has got
  // its first cluster since the last sync.
  //
  // After io, call it again: the volume still has what is not safe yet and writes all of it
  // once more, data first. After writes_lost it does not have it: see writes_lost().
  [[gnu::noinline]] task<result<void>> sync();

  // Another user of the same device (a volume on another slice of the disk) had a flush fail,
  // which may have lost writes of this volume too: as if it had been this one's.
  void other_flush_failed() noexcept { (void)flush_answered(false); }

  // --- paths --------------------------------------------------------------------------------
  // The root directory as a file handle (for list()).
  [[nodiscard]] file root() const noexcept {
    file f;
    f.root = true;
    f.attributes = attr::directory;
    f.first_cluster = l_.type == fat_type::fat32 ? l_.root_cluster : 0;
    f.mount = mount_number_;
    return f;
  }

  // The entry at `path` ("/a/b/c"; empty components skipped; "." and ".." are not
  // resolved and fail with invalid_name).
  task<result<entry_info>> stat(std::string_view path);

  // Opens a file or a directory. A file marked read-only opens in any mode, but a write or
  // truncate through the handle, and open_mode::truncate, fail with read_only; remove() does
  // not look at the mark.
  //
  // A power cut before the next sync() can leave an empty file of another name where one was
  // created: the short name that FAT gives a long one (NOTES~1.TXT), without the long one.
  // create() does not.
  task<result<file>> open(std::string_view path, open_mode m = {});

  // The same for one that is there: `open(path, {.write = write})`, without the code that makes
  // and cuts files. A program that only reads links none of it.
  task<result<file>> open_existing(std::string_view path, bool write = false);

  // Makes an empty file, or fails with exists. Whatever a power cut does during this call or
  // later, the file has this whole name or is not there. That costs a sync(); the file itself is
  // safe after the next one.
  task<result<void>> create(std::string_view path);

  // Makes a directory, or fails with exists. After a power cut it has this whole name and is empty,
  // or it is not there, as with create().
  task<result<file>> mkdir(std::string_view path);

  // Removes a file or an empty directory. The entry's removal is made durable (a sync)
  // before its clusters are freed.
  task<result<void>> remove(std::string_view path);

  // Gives `from` the name `to`, in the same directory or, for a file, in another (unsupported for
  // a directory). `to` must not exist, except as `from` itself in another spelling. It is durable
  // when this returns.
  //
  // A power cut during the call leaves the old name, the new one, or both, never neither. After
  // both, and after an error with needs_repair() set, repair() (check.hpp) leaves the file under
  // one of them, not always the new one, and an empty file under the other: a program looks for
  // both names, and takes the one with bytes. After any other error, and when out_of_space is
  // thrown for a refused frame without needs_repair(), the file still has its old name.
  // A handle to the file is not to be used afterwards: open it again.
  task<result<void>> rename(std::string_view from, std::string_view to);

  // --- directories -----------------------------------------------------------------------------
  // A handle for an entry next() listed (read-write unless the volume or the file is not).
  [[nodiscard]] file handle(const entry_info& entry) const noexcept {
    file f = to_file(entry);
    f.writable = (entry.attributes & attr::read_only) == 0;
    return f;
  }
  [[nodiscard]] dir_cursor list(const file& dir) const noexcept {
    dir_cursor c;
    c.fixed_root = dir.root && l_.type != fat_type::fat32;
    c.first_cluster = dir.root && l_.type == fat_type::fat32 ? l_.root_cluster : dir.first_cluster;
    c.cluster = c.first_cluster;
    c.of_file = !dir.is_dir();
    c.may_be_deleted = dir.may_be_deleted;
    c.mount = dir.mount;
    return c;
  }
  // The next entry (long name assembled; "." and "..", volume labels and deleted entries
  // skipped), or not_found at the end; not_dir when list() was given a file.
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
  // at or past the end). After an error the lease holds the bytes read before it. Two or more
  // whole sectors are read into the lease directly when its memory meets the device's
  // alignment there (offset and lease both at a multiple of it).
  task<std::pair<result<std::size_t>, vtr::lease>> read(file& f, std::uint64_t offset,
                                                        vtr::lease l);

  // Writes the lease's active region at `offset`, extending the file (a gap from the old
  // end is zero-filled). All clusters are allocated before any byte is written: with no
  // space, nothing changes. The lease comes back. Two or more whole sectors go to the device
  // directly, as read() says, before sync(). After an io error the size and the entry are as
  // before, the bytes in the range may have changed, and clusters it took stay with the
  // handle: write again through it, or they are lost until a repair.
  task<std::pair<result<std::size_t>, vtr::lease>> write(file& f, std::uint64_t offset,
                                                         vtr::lease l) {
    if (f.mount != mount_number_)
      co_return std::pair{result<std::size_t>(std::unexpected(error::invalid_argument)),
                          std::move(l)};
    auto r = co_await write_bytes(f, offset, l.bytes(), false);
    co_return std::pair{std::move(r), std::move(l)};
  }

  // Sets the size. Shrinking makes the new size durable (a sync) before the clusters past
  // it are freed; growing zero-fills.
  [[gnu::noinline]] task<result<void>> truncate(file& f, std::uint64_t size);

  // --- the FAT
  // ------------------------------------------------------------------------------------
  task<result<std::uint32_t>> fat_get(std::uint32_t n);

private:
  // --- the sector cache
  // ------------------------------------------------------------------------------
  std::byte* memory(std::size_t i) const noexcept { return mem_.data() + i * ss_; }
  static kind group(const cache_entry& e) noexcept { return e.fresh ? kind::data : e.content; }
  std::uint32_t clean_bit() const noexcept {
    return l_.type == fat_type::fat16 ? 0x8000u : 0x08000000u;
  }

  // The cached sector `lba`, without I/O: a hit (marked dirty for write and overwrite, and
  // zeroed for overwrite), or for overwrite a free or clean slot taken; else nullptr.
  std::byte* fast(std::uint64_t lba, kind k, access a) noexcept;

  // Writes the sector in slot `i`. A FAT sector goes to copy 0, or to the active one when mirroring
  // is off (its LBA is already that one's), and stays dirty while there are other copies: with
  // `copies` it goes to those, a FAT's size on, once copy 0 is safe.
  task<result<void>> write_back(std::size_t i, bool copies = false);

  // The cache slot for `lba`, read from the device unless `a` is overwrite (zero-filled
  // then); marked dirty for write and overwrite. A sector past the volume (the device may
  // hold more after it: another partition) is corrupt, never read or written. Every LBA
  // the volume computes from a checked layout is inside it; this also refuses one from a
  // caller's handle (file::entry), and stays true if a layout check is ever loosened.
  //
  // A read that fails is not tried again: the next one could be of another medium.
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
  // What a volume that reads by copies does about `lba`, which cannot be read. For sector(), a
  // sector of the first FAT: fills `slot` with what the second one has. For a scan (`place` is its
  // cursor): pass_over().
  [[gnu::noinline]] task<result<void>> second_copy(std::uint64_t lba, std::byte* slot,
                                                   dir_cursor* place);
  // Moves the cursor behind the directory's lost sector `lba`, or to the directory's end when `lba`
  // is of the FAT. io, and the cursor stays: the device does not answer, or has another volume.
  task<result<void>> pass_over(std::uint64_t lba, dir_cursor& place);
  // Named by mount_from_copies() alone, so that only a program that calls it links the two.
  using copy_reader = task<result<void>> (volume::*)(std::uint64_t, std::byte*, dir_cursor*);
  // What the mounts share. `by_copies`: null, or the volume must be read-only. `restores`: sector 0
  // may be lost, and then the volume takes no write until a checker has written it again.
  [[gnu::noinline]] task<result<void>> mount_with(D& dev, std::span<std::byte> cache,
                                                  mount_options o, copy_reader by_copies,
                                                  bool restores = false);

  // A run: whole sectors that go between the device and the caller's buffer in one request, not
  // through the cache. Returns how many one request may move to or from the start of `buffer`,
  // from byte `pos` of `f` (sector `lba`, in the handle's current cluster): what
  // block::run_sectors allows, through neighbouring clusters, as far as the cached FAT shows
  // them. 0 when that is fewer than two or `pos` is inside a sector: the cache then moves one.
  std::uint32_t run_at(file& f, std::uint64_t pos, std::uint64_t lba,
                       std::span<const std::byte> buffer, block::direction way) noexcept;

  // The slot block::slot_to_reuse chooses, ready for another sector: a dirty data one is
  // written back, and before a dirty metadata one everything is synced.
  task<result<std::size_t>> victim();

  // Takes the answer to a flush: afterwards all that was written is safe, or waits in the
  // cache to be written again (io), or is lost (writes_lost).
  result<void> flush_answered(bool safe) noexcept {
    if (safe) {
      flush_.succeeded(std::span<cache_entry>(cache_));
      return {};
    }
    flush_.failed(std::span<cache_entry>(cache_));
    fsinfo_dirty_ = true; // its sector is in no group: only this has it written again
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
      return std::unexpected(unproven_ ? error::reads_copy : error::needs_repair);
    return {};
  }
  // repair() finished: writes are safe, and unmount() may call the volume clean.
  void repaired() noexcept {
    needs_repair_ = unproven_ = met_copy_ = false;
    set_dirty_flag_ = true;
  }
  // repair() began: no write until it has finished, and the volume stays marked dirty.
  void require_repair() noexcept {
    needs_repair_ = true;
    set_dirty_flag_ = counted_ = false;
    tells_copy_ = false;
  }
  // After a sync: what is read next comes from the device.
  void empty_cache() noexcept {
    for (cache_entry& e : cache_)
      e = {};
  }

  static constexpr std::uint32_t fat12_state_byte = 37, fat12_dirty = 0x01;
  task<result<bool>> dirty_flag();
  // Sets or clears the dirty flag and makes it durable (a sync, or for FAT12 the boot
  // sector written and flushed: one byte changes, so a torn write leaves it old or new).
  [[gnu::noinline]] task<result<void>> set_dirty_flag(bool dirty);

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
  bool fat_peek(std::uint32_t n, std::uint32_t& v, std::uint64_t& miss) noexcept;
  // Sets entry `n` in the cache (nothing changes unless every sector it touches is there).
  bool fat_poke(std::uint32_t n, std::uint32_t v, std::uint64_t& miss) noexcept;
  task<result<void>> fat_put(std::uint32_t n, std::uint32_t v);

  // One allocation from the cache: a free cluster marked end of chain and linked after
  // `prev` (0: none), both entries changed only once both are cached. A miss keeps the
  // scan's progress (next_free_, alloc_tried_), so the retry goes on from there.
  // The free count is a hint (spec 5: FSInfo's may be wrong): only the scan says no_space.
  step alloc_step(std::uint32_t prev, std::uint32_t& out, std::uint64_t& miss) noexcept;

  // A free cluster linked after `prev`; zeroed when asked (its sectors then go out with
  // the data, before the FAT names it).
  task<result<std::uint32_t>> allocate(std::uint32_t prev, bool zero);

  // Frees the chain from `first` (bounded by the cluster count: a loop is corrupt).
  task<result<void>> free_chain(std::uint32_t first);

  // The cluster at chain index `index` of `f`, walking from its cached position, from the
  // cache; with `extend`, clusters are allocated to reach it (f.first_cluster set when the
  // file had none). Progress is kept in f across misses.
  step cluster_step(file& f, std::uint32_t index, bool extend, std::uint32_t& out,
                    std::uint64_t& miss) noexcept;
  task<result<std::uint32_t>> cluster_at(file& f, std::uint32_t index, bool extend = false);

  // The clusters f's chain has, counted up to `want` (it may have more). The walk starts
  // from the handle's cached position, which the last write left at its last cluster, so
  // an append costs a step or two, not a walk from the first cluster (P12S-40); it does not
  // move that position, which the write's first cluster then walks on from. Bounded like
  // cluster_step: a loop is corrupt.
  task<result<std::uint32_t>> chain_reach(const file& f, std::uint32_t want);

  // Clusters in the chain from `first` (bounded).
  task<result<std::uint32_t>> chain_length(std::uint32_t first);

  // Extends `f` as needed, zeroes from its old end to `offset` and writes `data` there; with
  // `zeros_only` (`data` is then empty) the zeros alone, for truncate().
  task<result<std::size_t>> write_bytes(file& f, std::uint64_t offset, std::span<std::byte> data,
                                        bool zeros_only);

  // Releases clusters an extension took past the chain's first `had` clusters.
  task<result<void>> undo_extend(file& f, std::uint32_t old_first, std::uint32_t had);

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
                   std::uint32_t cluster, std::uint32_t size) const noexcept;
  file to_file(const entry_record& e) const noexcept;
  // Writes a file's size, first cluster, attributes and write time into its entry.
  task<result<void>> update_entry(const file& f);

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
  step dir_step(dir_cursor& c, slot_pos& p, std::uint64_t& miss) noexcept;

  // A directory scan's state between entries: the long name being assembled.
  struct scan_state {
    explicit scan_state(entry_record& into) noexcept : e(into) {}
    entry_record& e; // the caller's, so that no step copies it; of use after step::ok only
    std::array<char16_t, 260> lfn{};
    std::uint8_t expect = 0, checksum = 0, lfn_slots = 0;
    bool lfn_ok = false;
    std::size_t lfn_len = 0;
    [[nodiscard]] std::u16string_view long_name() const noexcept { return {lfn.data(), lfn_len}; }
    void drop_long_name() noexcept {
      lfn_ok = false;
      lfn_slots = 0;
    }
  };
  // Scans on from the cursor through cached sectors to the next live entry (labels and
  // deleted entries skipped; "." and ".." returned): ok (in s.e, and with has_long_name its
  // long_name()), end (the end marker or the directory's end), miss (sector `miss` of kind `mk`
  // is needed; the cursor stays at the slot that needs it), corrupt.
  step scan_step(dir_cursor& c, scan_state& s, std::uint64_t& miss, kind& mk) noexcept;
  // Brings a sector that scan_step() misses into the cache. On a volume that reads by copies one
  // that cannot be read is passed over, and the long name that it was in the middle of is dropped.
  [[gnu::noinline]] task<result<void>> load_or_pass(dir_cursor& c, scan_state& s, std::uint64_t lba,
                                                    kind k);
  // The name of the entry in `s`, which is `out` itself.
  static void put_name(const scan_state& s, entry_info& out) noexcept;

  // What a search is for: a name (the long one, or the short one as text, in any spelling), or
  // without one any entry at all.
  struct wanted {
    std::string_view name{};
    entry_info* named = nullptr; // the object for the entry, when its name is asked for too
    bool exact = false;          // the answer: it has `name` in this spelling
  };
  static bool matches(const scan_state& s, wanted& what) noexcept;
  // The first such entry of `dir` ("." and ".." aside), in `out`; not_found if none, or io when a
  // sector was passed over that may have it.
  [[gnu::noinline]] task<result<void>> search(const file& dir, wanted& what, entry_record& out);
  // The same for a name, which is checked first.
  task<result<void>> find(const file& dir, wanted& what, entry_record& out) {
    if (name_size(what.name) == 0 || what.name == "." || what.name == "..")
      co_return std::unexpected(error::invalid_name);
    co_return co_await search(dir, what, out);
  }

  task<result<bool>> dir_is_empty(const file& dir);

  // Puts cluster 0 and size 0 into the free slots, and makes that durable (a sync, only when it
  // changes one): a power cut that tears the entry written there next must not leave its name on a
  // deleted entry's cluster. `end` (lba 0: none) is a slot that the directory now ends at, though
  // something stands there: it becomes the end mark, as does each of the slots that holds an entry
  // from behind the old end. `whole`: the slots before the last one also get the attribute of a
  // long name's part, so that a torn one is never read as a file with a senseless name; and there
  // is a sync also when the last one had such a part.
  task<result<void>> set_claims(std::span<const slot_pos> slots, slot_pos end, bool whole);

  // The first cluster in a short entry.
  std::uint32_t first_cluster(const std::byte* entry) const noexcept {
    const std::uint32_t high = l_.type == fat_type::fat32 ? load_le16(entry + 20) : 0u;
    return (high << 16) | load_le16(entry + 26);
  }

  // A file whose entry got its first cluster and is not synced yet. sync() writes such an entry
  // with the size 0 first: a torn write may mix the cluster's number from two, and without a
  // size it has no claim on what it names.
  struct new_file {
    std::uint32_t lba = 0, offset = 0; // its entry: a FAT volume has less than 2^32 sectors
    std::uint32_t size = 0;            // while it is hidden; 0: it is not
  };
  // Takes the sizes of new_ out of the cached directory sectors; false: there are none.
  bool hide_new_sizes() noexcept;
  void show_new_sizes() noexcept;

  // The number of a tail that no short name in `dir` has with `basis` (6.2: a long name's short one
  // always has a tail): the first free one of the first sixteen, else the one behind the largest.
  // One look through the directory, and four more when somebody took the last number. `scratch` is
  // for the entries it reads.
  [[gnu::noinline]] task<result<std::uint32_t>> free_tail(const file& dir, const short_name& basis,
                                                          entry_record& scratch);
  // Makes the entries for `name` in `dir` (long-name slots and the short one), and says in `out`
  // where. `whole`: for a caller who then keeps the short one from counting until a sync has
  // saved the others; no cut leaves another name then.
  [[gnu::noinline]] task<result<void>> create_entry(const file& dir, std::string_view name,
                                                    std::uint8_t attributes, std::uint32_t cluster,
                                                    entry_record& out, bool whole = false);
  // After create_entry(..., true) for a new name: saves the entry before it counts. A failure
  // takes it back.
  [[gnu::noinline]] task<result<void>> finish_entry(const entry_record& made);
  // The slots of create_entry(): `total` free ones after another, the directory grown if needed.
  // `end`: the slot after them when it becomes the directory's end and is not empty.
  [[gnu::noinline]] task<result<void>> free_slots(const file& dir, std::uint32_t total,
                                                  entry_record& out, slot_pos& end);

  // The entry at `path`, with its directory `dir`, also when it is not_found. what.name becomes
  // its name there. That is empty after a success for the root, which has no entry, and after a
  // failure when there is no such directory.
  [[gnu::noinline]] task<result<void>> locate(std::string_view path, file& dir, wanted& what,
                                              entry_record& out);
  // The first byte of a slot, which says whether it counts.
  task<result<void>> set_first_byte(slot_pos at, std::byte value);
  // Deletes an entry, and syncs. Its short part goes first and alone: torn off without it, the
  // parts of its long name would leave the file under its short name (NOTES~1.TXT).
  [[gnu::noinline]] task<result<void>> delete_entry(const entry_record& entry);
  // The entry a rename() makes for a file that has one, or create() for a new file. Leaving its
  // scope before the call is done (an error, a refused frame) takes it back while the device
  // has nothing that counts.
  // After that needs_repair() is set: with two entries, removing one name would free the
  // clusters of the other, and a file that grew would leave two sizes, which a repair cannot
  // tell apart.
  struct second_entry {
    volume* of; // null: settled
    const entry_record& entry;
    bool counts = false; // it has its first byte, in the cache
    bool tried = false;  // a sync began to write that
    ~second_entry();
  };

  task<result<void>> write_fsinfo();

  D* dev_ = nullptr;
  std::span<std::byte> mem_{};
  std::uint32_t ss_ = 512;
  block::transfer_limits limits_{}; // of one request, from the device's geometry
  layout l_{};
  std::array<cache_entry, CacheSectors> cache_{};
  std::uint64_t clock_ = 0;
  bool ro_ = false, was_dirty_ = false, set_dirty_flag_ = false, needs_repair_ = false;
  // The dirty flag on the disk itself, which says dirty whenever the volume takes writes: set
  // and flushed since the mount; and, after unmount() began to clear it, perhaps clear.
  bool marked_dirty_ = false, closing_ = false;
  bool fsinfo_dirty_ = false;
  // A sector of the first FAT that cannot be read is reads_copy, or with `by_copies_` the second
  // one's bytes; false while the volume takes writes or is repaired: then it is io.
  bool tells_copy_ = false;
  copy_reader by_copies_ = nullptr;
  bool met_copy_ = false; // reads_copy()
  bool unproven_ = false; // needs_repair_ stays: repair() found no proof that the copy is as new
  block::flush_state flush_{};     // of what was written since the last flush that succeeded
  std::uint16_t mount_number_ = 1; // file::mount of this mount's handles; it wraps
  bool claims_set_ = false;        // set_claims() needs a sync, and none since has succeeded
  bool counted_ = false;           // free_count_ is free_bytes()'s own count, kept up to date
  std::array<new_file, 8> new_{};  // one more makes a sync
  std::size_t new_count_ = 0;
  std::uint32_t free_count_ = 0xffffffffu, next_free_ = 2, alloc_tried_ = 0;
  std::uint16_t date_ = (1 << 5) | 1, time_ = 0;
  volume_stats stats_{};
};

} // namespace vtr::fat

#include <vtr/fat/detail/fat_dir_impl.hpp>    // IWYU pragma: export
#include <vtr/fat/detail/fat_impl.hpp>        // IWYU pragma: export
#include <vtr/fat/detail/fat_rename_impl.hpp> // IWYU pragma: export
#include <vtr/fat/detail/fat_table_impl.hpp>  // IWYU pragma: export
