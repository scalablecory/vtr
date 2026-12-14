// What exFAT operations cost over the simulated device (no I/O latency: the volume's own
// work, its cache and the device model): a path lookup in a directory of 64 long names
// (each compared through the up-case table), a 64 KiB sequential write and read through a
// 16-sector cache, and a create-and-remove.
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

VTR_BENCH_MAIN
