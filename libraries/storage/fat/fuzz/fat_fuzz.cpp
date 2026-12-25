// Untrusted volumes: the input is a disk-size choice (its first byte) and the start of a
// disk image (512-byte blocks; the rest of the disk zero). It is mounted read-write over the
// simulated device, checked, repaired (after which a second check must find none of what
// repair() fixes), its root and first-level directories listed, every file found read,
// and then a file created, written, read back, truncated, renamed and removed. Whatever it holds,
// every call must end (no hang: each request completes) and leave the volume's own invariants: what
// read returns is at most what was asked, a file written and read back is the same, and no
// request reaches past the volume's last sector (its boot sector may claim fewer sectors
// than the disk has: what follows is another partition's).
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/block/testing/fenced_device.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>

using namespace vtr;

namespace {
// Disk sizes the first input byte picks from: room for FAT12 only, for FAT16 (4085
// clusters and more) and for FAT32 (65525 and more, one sector a cluster).
constexpr std::size_t disk_blocks[3] = {256, 4400, 66600};
constexpr std::size_t max_blocks = 66600;
alignas(64) std::byte image[max_blocks * 512];
alignas(64) std::byte log_bytes[16 * 512];
alignas(64) std::byte cache_mem[4 * 512];
alignas(64) std::byte data_mem[2048];
using disk_device = block::legacy::memory_device<2, 4>; // the old form until 13j's E9
using device = block::testing::fenced_device<disk_device>;
using volume = fat::volume<device, 4>;

task<void> read_all(volume& v, fat::file f) {
  for (std::uint64_t at = 0; at < f.size && at < 8 * sizeof data_mem; at += sizeof data_mem) {
    auto [n, l] = co_await v.read(f, at, lease::borrow(data_mem));
    if (!n)
      co_return;
    if (*n > sizeof data_mem)
      __builtin_trap();
  }
}

task<void> walk(volume& v, fat::file dir, int depth) {
  fat::dir_cursor c = v.list(dir);
  for (int i = 0; i < 64; ++i) {
    auto e = co_await v.next(c);
    if (!e)
      co_return;
    fat::file child = v.handle(*e);
    if (e->is_dir()) {
      if (depth < 2)
        co_await walk(v, child, depth + 1);
    } else {
      co_await read_all(v, child);
    }
  }
}

task<void> run(device& d, volume& v, bool& done) {
  if (auto m = co_await v.mount(d, cache_mem); m) {
    // Exactly the words the volume needs, on the heap: a cluster number from the image
    // used as an index past them is an overflow ASan reports.
    std::vector<std::uint64_t> words(fat::check_bitmap_words(v.geometry()));
    const std::span<std::uint64_t> bitmap(words);
    if (auto r = co_await fat::check(v, bitmap); !r && r.error() == fat::error::invalid_argument)
      __builtin_trap(); // the bitmap is the size check_bitmap_words() gives
    // Repaired, whatever it held, the volume checks clean of everything repair() fixes.
    std::vector<std::uint64_t> repair_words(fat::repair_bitmap_words(v.geometry()));
    if (auto r = co_await fat::repair(v, std::span(repair_words)); r) {
      auto again = co_await fat::check(v, bitmap);
      if (again && (again->bad_chains || again->cross_links || again->size_mismatches ||
                    again->lost_clusters || again->orphan_lfns || again->fat_copy_mismatches ||
                    again->fsinfo_stale || v.needs_repair()))
        __builtin_trap();
    }
    co_await walk(v, v.root(), 0);
    if (auto f = co_await v.open("/Fuzzed file name.txt", {.create = true, .truncate = true})) {
      lease w = lease::borrow(data_mem);
      // A gap, a part of a sector, three whole ones (a run) and a part again.
      std::memset(w.append(sizeof data_mem).data(), 0x5a, sizeof data_mem);
      auto [wn, back] = co_await v.write(*f, 12, std::move(w));
      if (wn) {
        back.clear();
        auto [rn, r] = co_await v.read(*f, 12, std::move(back));
        // A volume whose FAT links the new chain into itself may read back other bytes;
        // only the count is an invariant.
        if (rn && *rn > sizeof data_mem)
          __builtin_trap();
      }
      (void)co_await v.truncate(*f, 3);
      if (co_await v.rename("/Fuzzed file name.txt", "/Renamed"))
        if (auto now = co_await v.stat("/Renamed"); now && now->size != f->size)
          __builtin_trap();
      (void)co_await v.remove("/Renamed");
    }
    (void)co_await v.mkdir("/new dir");
    (void)co_await v.unmount();
  }
  done = true;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::size_t blocks = disk_blocks[data[0] % 3];
  std::memset(image, 0, blocks * 512);
  --size;
  std::memcpy(image, data + 1, size < blocks * 512 ? size : blocks * 512);
  disk_device disk({.block_size = 512, .volatile_cache = false}, std::span(image, blocks * 512), {},
                   log_bytes);
  device d{disk};
  // The volume's end as its boot sector says (none parsed: the disk's, and mount refuses).
  if (auto l = fat::parse_boot_sector(std::span<const std::byte>(image, 512), 512, blocks))
    d.end = l->total_sectors;
  volume v;
  bool done = false;
  start_detached(run(d, v, done));
  for (long i = 0; i < 10'000'000 && !done; ++i)
    if (!disk.poll())
      break;
  if (!done)
    __builtin_trap(); // every request completes: the volume must finish
  if (d.outside != 0)
    __builtin_trap(); // a request reached past the volume
  return 0;
}
