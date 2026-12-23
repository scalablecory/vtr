// Untrusted volumes: the input is a disk-size choice (its first byte) and the start of a
// disk image (512-byte blocks; the rest of the disk zero). It is mounted read-write over
// the simulated device (boot region, checksums, the root's bitmap and up-case entries, the
// up-case table), checked, repaired (after which a second check must find none of what
// repair() fixes), its root and first-level directories listed, every file found
// read, and then a file created, written, read back, truncated, renamed and removed and a
// directory made. Whatever the image holds, every call must end (no hang: each request
// completes) and keep the volume's own invariants: what read returns is at most what was
// asked, and no request reaches past the volume's last sector (its boot sector may claim
// fewer sectors than the disk has: what follows is another partition's).
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/block/testing/fenced_device.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>

using namespace vtr;

namespace {
// Disk sizes the first input byte picks from: the 1 MiB minimum, and 2 MiB.
constexpr std::size_t disk_blocks[2] = {2048, 4096};
constexpr std::size_t max_blocks = 4096;
alignas(64) std::byte image[max_blocks * 512];
alignas(64) std::byte log_bytes[16 * 512];
alignas(64) std::byte cache_mem[4 * 512];
alignas(64) std::byte data_mem[2048];
std::uint32_t upcase_mem[exfat::upcase_room];
using disk_device = block::legacy::memory_device<2, 4>; // the old form until 13j's E9
using device = block::testing::fenced_device<disk_device>;
using volume = exfat::volume<device, 4>;

task<void> read_all(volume& v, exfat::file f) {
  for (std::uint64_t at = 0; at < f.size && at < 8 * sizeof data_mem; at += sizeof data_mem) {
    auto [n, l] = co_await v.read(f, at, lease::borrow(data_mem));
    if (!n)
      co_return;
    if (*n > sizeof data_mem)
      __builtin_trap();
  }
}

task<void> walk(volume& v, exfat::file dir, int depth) {
  exfat::dir_cursor c = v.list(dir);
  for (int i = 0; i < 64; ++i) {
    auto e = co_await v.next(c);
    if (!e)
      co_return;
    exfat::file child = v.handle(*e);
    child.writable = false;
    if (e->is_dir()) {
      if (depth < 2)
        co_await walk(v, child, depth + 1);
    } else {
      co_await read_all(v, child);
    }
  }
}

task<void> run(device& d, volume& v, bool& done) {
  if (auto m = co_await v.mount(d, cache_mem, upcase_mem); m) {
    // Known only now: the main boot region says where the volume ends, or its backup.
    d.end = v.geometry().volume_length;
    // Exactly the words the volume needs, on the heap: a cluster number from the image
    // used as an index past them is an overflow ASan reports.
    std::vector<std::uint64_t> words(exfat::check_bitmap_words(v.geometry()));
    const std::span<std::uint64_t> bitmap(words);
    if (auto r = co_await exfat::check(v, bitmap);
        !r && r.error() == exfat::error::invalid_argument)
      __builtin_trap(); // the bitmap is the size check_bitmap_words() gives
    // Repaired, whatever it held, the volume checks clean of everything repair() fixes.
    std::vector<std::uint64_t> repair_words(exfat::repair_bitmap_words(v.geometry()));
    exfat::repair_report fixed;
    const auto found = co_await exfat::repair(v, repair_words, &fixed);
    if (!found && (!v.needs_repair() || (fixed.undecided != 0 && fixed.changed())))
      __builtin_trap(); // it gave up: nothing changed where it could not decide, no writes
    if (found) {
      // A file is deleted only for its first cluster (out of range, or another's), never
      // for a length: that is cut.
      if (fixed.sets_removed >
          std::uint64_t{found->bad_chains} + found->cross_links + found->directories)
        __builtin_trap();
      auto again = co_await exfat::check(v, bitmap);
      if (again && (again->cross_links || again->unallocated_in_use || again->bad_chains ||
                    again->size_mismatches || again->lost_clusters || again->bad_sets ||
                    again->orphan_entries || again->invalid_directories || v.needs_repair()))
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
        if (rn && *rn > sizeof data_mem)
          __builtin_trap();
      }
      (void)co_await v.truncate(*f, 3);
      (void)co_await v.truncate(*f, 5000);
      (void)co_await v.rename("/Fuzzed file name.txt", "/Renamed");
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
  const std::size_t blocks = disk_blocks[data[0] % 2];
  std::memset(image, 0, blocks * 512);
  --size;
  std::memcpy(image, data + 1, size < blocks * 512 ? size : blocks * 512);
  disk_device disk({.block_size = 512, .volatile_cache = false}, std::span(image, blocks * 512), {},
                   log_bytes);
  device d{disk};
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
