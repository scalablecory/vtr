// What a request costs on the simulated device: submit, complete through poll(), resume
// (the op_table and awaiter path every backend shares), for a 4 KiB read and an unflushed
// 4 KiB write with its log copy; and a power cut replaying 64 unflushed writes.
#include <vtr/bench/bench.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/block/read_write.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>

using namespace vtr;

namespace {
alignas(64) std::byte media[1024 * 4096], cache[1024 * 4096], log_bytes[256 * 4096];
alignas(64) std::byte buf[4096];
using device = block::memory_device<8, 64>;

task<void> reads(device& d, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto c = co_await d.read_blocks(i % 1024, 1, lease::borrow(buf));
    bench::do_not_optimize(c);
  }
}
task<void> writes(device& d, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = lease::borrow(buf);
    l.commit(4096);
    auto c = co_await d.write_blocks(i % 1024, std::move(l));
    bench::do_not_optimize(c);
  }
}
void drive(device& d, task<void> t) {
  start_detached(std::move(t));
  while (d.poll()) {
  }
}
} // namespace

BENCHMARK("block: 4 KiB read on the simulated device (submit, poll, resume)", n) {
  device d({.block_size = 4096}, media, cache, log_bytes);
  drive(d, reads(d, n));
}

BENCHMARK("block: unflushed 4 KiB write on the simulated device (with its log copy)", n) {
  device d({.block_size = 4096}, media, cache, log_bytes);
  drive(d, writes(d, n));
}

// The same bytes by block::write(), which copies them into pages of its own, and with a lease: what
// the one line costs over the request itself.
namespace {
alignas(4096) std::byte large[64 * 1024];

task<void> leased(device& d, std::span<std::byte> bytes, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    lease data = lease::borrow(bytes);
    data.commit(static_cast<std::uint32_t>(bytes.size()));
    auto c = co_await d.write_blocks(0, std::move(data));
    bench::do_not_optimize(c);
  }
}
task<void> in_one_line(device& d, std::span<const std::byte> bytes, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    co_await block::write(d, 0, bytes);
}
} // namespace

BENCHMARK("block: write 4 KiB with a lease", n) {
  device d({.block_size = 4096, .volatile_cache = false}, media, {}, {});
  drive(d, leased(d, std::span(large).first(4096), n));
}
BENCHMARK("block: write 4 KiB by block::write", n) {
  device d({.block_size = 4096, .volatile_cache = false}, media, {}, {});
  drive(d, in_one_line(d, std::span(large).first(4096), n));
}
BENCHMARK("block: write 64 KiB with a lease", n) {
  device d({.block_size = 4096, .volatile_cache = false}, media, {}, {});
  drive(d, leased(d, large, n));
}
BENCHMARK("block: write 64 KiB by block::write", n) {
  device d({.block_size = 4096, .volatile_cache = false}, media, {}, {});
  drive(d, in_one_line(d, large, n));
}

BENCHMARK("block: power cut replaying 64 unflushed 4 KiB writes", n) {
  device d({.block_size = 4096}, media, cache, log_bytes);
  for (std::uint64_t i = 0; i < n; ++i) {
    drive(d, writes(d, 64));
    d.power_cut({.seed = i + 1});
    d.power_on();
  }
}

VTR_BENCH_MAIN
