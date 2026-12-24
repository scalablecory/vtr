// What exFAT operations cost over the simulated device (no I/O latency: the volume's own
// work, its cache and the device model): a path lookup in a directory of 64 long names
// (each compared through the up-case table) and in directories of 1000, found last or not
// there; a 64 KiB sequential write and read through a 16-sector cache; a create-and-remove;
// and the search for the one free cluster of a volume.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vtr/bench/bench.hpp>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>

using namespace vtr;

namespace {
constexpr std::size_t blocks = 40960; // 20 MiB
alignas(64) std::byte media[blocks * 512];
alignas(64) std::byte log_bytes[8 * 512];
alignas(64) std::byte cache_mem[16 * 512];
alignas(64) std::byte scratch_mem[64 * 512];
alignas(64) std::byte data_mem[65536];
std::uint32_t upcase_mem[exfat::upcase_room];
using device = block::legacy::memory_device<4, 8>; // the old form until 13j's E9
using volume = exfat::volume<device, 16>;

void drive(device& d, task<void> t) {
  start_detached(std::move(t));
  while (d.poll()) {
  }
}

// A case whose set-up or answer is not what its name says measures something else.
void expect(bool as_named) {
  if (!as_named) {
    std::fputs("exfat_bench: a case did not do what its name says\n", stderr);
    std::abort();
  }
}

task<void> setup(device& d, volume& v) {
  (void)co_await exfat::format(d, scratch_mem);
  (void)co_await v.mount(d, cache_mem, upcase_mem);
  (void)co_await v.mkdir("/dir");
  for (int i = 0; i < 64; ++i) {
    char name[64];
    std::snprintf(name, sizeof name, "/dir/a file with a long name %d.txt", i);
    (void)co_await v.open(name, {.create = true});
  }
  auto f = co_await v.open("/big.bin", {.create = true});
  lease w = lease::borrow(data_mem);
  w.commit(sizeof data_mem);
  (void)co_await v.write(*f, 0, std::move(w));
  (void)co_await v.sync();
}

task<void> lookups(volume& v, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(co_await v.stat("/dir/a file with a long name 63.txt"));
}
task<void> writes(volume& v, std::uint64_t n) {
  auto f = co_await v.open("/big.bin");
  for (std::uint64_t i = 0; i < n; ++i) {
    lease w = lease::borrow(data_mem);
    w.commit(sizeof data_mem);
    bench::do_not_optimize(co_await v.write(*f, 0, std::move(w)));
  }
}
task<void> reads(volume& v, std::uint64_t n) {
  auto f = co_await v.open("/big.bin");
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(co_await v.read(*f, 0, lease::borrow(data_mem)));
}
task<void> churn(volume& v, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    (void)co_await v.open("/churn.txt", {.create = true});
    (void)co_await v.remove("/churn.txt");
  }
}

struct world {
  device d{{.block_size = 512, .volatile_cache = false}, media, {}, log_bytes};
  volume v;
  world() { drive(d, setup(d, v)); }
};

// Directories of 1000 files: /same, whose names have 32 characters and differ near their end,
// and /mixed, whose names have 12 to 51.
constexpr int many = 1000;
void same_name(char (&out)[96], int i) {
  std::snprintf(out, sizeof out, "/same/a file with a long name %04d.txt", i);
}
void mixed_name(char (&out)[96], int i) {
  std::snprintf(out, sizeof out, "/mixed/%.*s%04d.txt", 4 + i * 7 % 40,
                "a file with a name of some other length than the next", i);
}
alignas(64) std::byte directory_media[4096 * 512], directory_log[8 * 512],
    directory_cache[16 * 512];
std::uint32_t directory_upcase[exfat::upcase_room];
task<void> fill_directories(device& d, volume& v) {
  (void)co_await exfat::format(d, scratch_mem);
  (void)co_await v.mount(d, directory_cache, directory_upcase);
  (void)co_await v.mkdir("/same");
  (void)co_await v.mkdir("/mixed");
  for (int i = 0; i < many; ++i) {
    char name[96];
    same_name(name, i);
    expect((co_await v.open(name, {.create = true})).has_value());
    mixed_name(name, i);
    expect((co_await v.open(name, {.create = true})).has_value());
  }
  (void)co_await v.sync();
}
task<void> find(volume& v, const char* path, bool there, std::uint64_t n) {
  expect((co_await v.stat(path)).has_value() == there);
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(co_await v.stat(path));
}
// Made before main(): made by the first case's first run, it would be timed with it, and the
// harness would choose one iteration.
struct directories {
  device disk{{.block_size = 512, .volatile_cache = false}, directory_media, {}, directory_log};
  volume vol;
  directories() { drive(disk, fill_directories(disk, vol)); }
} many_files;
void find_in(void (*name_of)(char (&)[96], int), int which, std::uint64_t n) {
  char name[96];
  name_of(name, which);
  drive(many_files.disk, find(many_files.vol, name, which < many, bench::smoke() ? 2 : n));
}

// A volume of 512-byte clusters with one of them free: each write takes it, after a search of
// the whole bitmap, and the truncation gives it back.
task<void> fill_volume(device& d, volume& v) {
  (void)co_await exfat::format(d, scratch_mem, {.sectors_per_cluster = 1});
  (void)co_await v.mount(d, cache_mem, upcase_mem);
  auto one = co_await v.open("/one.bin", {.create = true});
  auto f = co_await v.open("/fill.bin", {.create = true});
  expect(one.has_value() && f.has_value());
  for (std::uint32_t size = sizeof data_mem; size >= 512;) {
    lease w = lease::borrow(std::span(data_mem).first(size));
    w.commit(size);
    if (!(co_await v.write(*f, f->size, std::move(w))).first)
      size /= 2;
  }
  (void)co_await v.truncate(*f, f->size - 512);
  (void)co_await v.sync();
}
task<void> take_the_last(volume& v, std::uint64_t n) {
  auto f = co_await v.open("/one.bin");
  for (std::uint64_t i = 0; i < n; ++i) {
    lease w = lease::borrow(std::span(data_mem).first(512));
    w.commit(512);
    expect((co_await v.write(*f, 0, std::move(w))).first.has_value());
    (void)co_await v.truncate(*f, 0);
  }
}
struct full {
  device disk{{.block_size = 512, .volatile_cache = false}, media, {}, log_bytes};
  volume vol;
  full() { drive(disk, fill_volume(disk, vol)); }
};
} // namespace

BENCHMARK("exfat: stat of the 64th long name in a directory", n) {
  static world w;
  drive(w.d, lookups(w.v, n));
}
BENCHMARK("exfat: 64 KiB overwrite of a file (16-sector cache)", n) {
  static world w;
  drive(w.d, writes(w.v, n));
}
BENCHMARK("exfat: 64 KiB read of a file (16-sector cache)", n) {
  static world w;
  drive(w.d, reads(w.v, n));
}
BENCHMARK("exfat: create and remove a file (a sync each)", n) {
  static world w;
  drive(w.d, churn(w.v, n));
}
BENCHMARK("exfat: stat of the last of 1000 names of one length", n) {
  find_in(same_name, many - 1, n);
}
BENCHMARK("exfat: stat of a missing name among 1000 of its length", n) {
  find_in(same_name, many, n);
}
BENCHMARK("exfat: stat of the last of 1000 names of mixed length", n) {
  find_in(mixed_name, many - 1, n);
}
BENCHMARK("exfat: stat of a missing name among 1000 of mixed length", n) {
  find_in(mixed_name, many, n);
}
BENCHMARK("exfat: take and give back the one free cluster of 40000", n) {
  static full w;
  drive(w.disk, take_the_last(w.vol, bench::smoke() ? 2 : n));
}

VTR_BENCH_MAIN
