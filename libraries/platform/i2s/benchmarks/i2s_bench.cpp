// The per-buffer cost of the I2S machinery (a slot, the queue, the frame clock and the
// completion through the simulated controller; its time is virtual, so the number is the
// code's cost, not the wire's) and the sample helpers a driver or a mixer uses.
#include <array>
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace i2s = vtr::i2s;

namespace {
vtr::task<void> loop(i2s::sim::controller<4>::port& p, vtr::buffer_pool& pool, std::uint64_t n,
                     std::uint64_t& sum) {
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease l = pool.try_acquire();
    l.append(16 * 4); // 16 stereo 16-bit frames
    auto c = co_await p.write(std::move(l));
    sum += c.transferred;
  }
}
} // namespace

BENCHMARK("i2s: 16-frame buffer through the simulated controller", n) {
  i2s::sim::controller<4> ctl;
  auto p = ctl.open({});
  vtr::fixed_buffer_pool<64, 2> pool;
  std::uint64_t sum = 0;
  vtr::start_detached(loop(*p, pool, n, sum));
  while (ctl.in_flight() != 0)
    if (!ctl.poll())
      ctl.advance_to(ctl.next_due());
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("i2s: store and load a 24-bit sample", n) {
  std::array<std::byte, 128> b{};
  std::int64_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto at = static_cast<std::uint32_t>(i & 31);
    i2s::store_sample(b, at, 24, static_cast<std::int32_t>(i) - 4096);
    acc += i2s::load_sample(b, at, 24);
  }
  vtr::bench::do_not_optimize(acc);
}

VTR_BENCH_MAIN
