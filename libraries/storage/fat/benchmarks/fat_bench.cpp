// What FAT operations cost over the simulated device (no I/O latency: the volume's own
// work, its cache and the device model): a path lookup in a directory of 64 long names,
// a 64 KiB sequential write and read through a 16-sector cache, 512-byte appends to a
// long file, a create-and-remove, and the search for the one free cluster of a volume.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vtr/bench/bench.hpp>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>

using namespace vtr;

namespace {
constexpr std::size_t blocks = 40960; // 20 MiB, FAT16
alignas(64) std::byte media[blocks * 512];
alignas(64) std::byte log_bytes[8 * 512];
alignas(64) std::byte cache_mem[16 * 512];
alignas(64) std::byte scratch_mem[64 * 512];
alignas(64) std::byte data_mem[65536];
using device = block::legacy::memory_device<4, 8>; // the old form until 13j's E9
using volume = fat::volume<device, 16>;

void drive(device& d, task<void> t) {
  start_detached(std::move(t));
  while (d.poll()) {
  }
}

task<void> setup(device& d, volume& v) {
  (void)co_await fat::format(d, scratch_mem);
  (void)co_await v.mount(d, cache_mem);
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
  auto g = co_await v.open("/log.bin", {.create = true});
  for (std::uint32_t at = 0; at < (4u << 20); at += sizeof data_mem) {
    lease x = lease::borrow(data_mem);
    x.commit(sizeof data_mem);
    (void)co_await v.write(*g, at, std::move(x));
  }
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
// 512-byte appends to a file of 4 to 8 MiB (8192 to 16384 clusters): each costs the same
// whatever the file's length (P12S-40: no walk of the chain from its first cluster).
task<void> appends(volume& v, std::uint64_t n) {
  auto f = co_await v.open("/log.bin");
  for (std::uint64_t i = 0; i < n; ++i) {
    if (f->size >= (8u << 20))
      (void)co_await v.truncate(*f, 4u << 20);
    lease w = lease::borrow(std::span(data_mem).first(512));
    w.commit(512);
    bench::do_not_optimize(co_await v.write(*f, f->size, std::move(w)));
  }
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

// A case whose set-up or answer is not what its name says measures something else.
void expect(bool as_named) {
  if (!as_named) {
    std::fputs("fat_bench: a case did not do what its name says\n", stderr);
    std::abort();
  }
}

// A volume of 512-byte clusters with one of them free: each write takes it, after a search of
// the whole FAT, and the truncation gives it back.
task<void> fill_volume(device& d, volume& v, fat::format_options::type_choice type) {
  expect(
      (co_await fat::format(d, scratch_mem, {.type = type, .sectors_per_cluster = 1})).has_value());
  (void)co_await v.mount(d, cache_mem);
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
  explicit full(fat::format_options::type_choice type) {
    drive(disk, fill_volume(disk, vol, type));
  }
};
} // namespace

BENCHMARK("fat: stat of the 64th long name in a directory", n) {
  static world w;
  drive(w.d, lookups(w.v, n));
}
BENCHMARK("fat: 64 KiB overwrite of a file (16-sector cache)", n) {
  static world w;
  drive(w.d, writes(w.v, n));
}
BENCHMARK("fat: 64 KiB read of a file (16-sector cache)", n) {
  static world w;
  drive(w.d, reads(w.v, n));
}
BENCHMARK("fat: 512-byte append to a 4 to 8 MiB file (16-sector cache)", n) {
  static world w;
  drive(w.d, appends(w.v, n));
}
BENCHMARK("fat: create and remove a file (two syncs each)", n) {
  static world w;
  drive(w.d, churn(w.v, n));
}
BENCHMARK("fat: take and give back the one free cluster of 40000 (FAT16)", n) {
  static full w(fat::format_options::type_choice::fat16);
  drive(w.disk, take_the_last(w.vol, bench::smoke() ? 2 : n));
}

VTR_BENCH_MAIN
