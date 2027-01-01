// GEM driver costs per frame against the register model (testing/sim_gem.hpp, transmitted
// frames not recorded): receive (the model fills the buffer at its pointer, writes the
// descriptor back and reads the next; the driver completes the receive and posts the fresh
// lease) and transmit (post, the start bit, the model sends and sets used, reclaim on the
// next poll). The model's own work (its register lookups, the memcpy into the receive
// buffer, the mapping checks) is included.
#include <vtr/bench/bench.hpp>
#include <vtr/cadence/testing/sim_gem.hpp>

using namespace vtr;

namespace {
using driver =
    cadence::gem_device<cadence::testing::sim_gem::space::bus_type, cadence::testing::host_dma>;
struct fixture {
  alignas(64) static inline std::byte rings[driver::memory_needed(256, 256)];
  cadence::testing::host_dma dma;
  cadence::testing::sim_gem dev{dma, [] {
                                  cadence::testing::sim_gem::options o;
                                  o.record_tx = false;
                                  return o;
                                }()};
  fixed_buffer_pool<2048, 512> pool;
  struct standing_clock {
    time::instant now() const noexcept { return {}; }
  } clock;
  driver drv;
  fixture() {
    if (!drv.init(dev.bus(), dma, rings, pool, clock, {}))
      __builtin_trap();
  }
};

void receive(std::uint64_t n, std::size_t size) {
  fixture f;
  std::vector<std::byte> frame(size, std::byte{0x5a});
  for (int i = 0; i < 6; ++i)
    frame[i] = std::byte{0xff};
  for (std::uint64_t i = 0; i < n; ++i) {
    f.dev.deliver(frame);
    auto a = f.drv.receive(f.pool.try_acquire());
    if (!a.await_ready())
      __builtin_trap();
    auto c = a.await_resume();
    bench::do_not_optimize(c.buffer.size());
  }
}

void transmit(std::uint64_t n, std::size_t size) {
  fixture f;
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = f.pool.try_acquire();
    l.append(static_cast<std::uint32_t>(size));
    if (!f.drv.try_transmit(std::move(l)))
      __builtin_trap();
    f.drv.poll(); // reclaims the completed descriptor
  }
}
} // namespace

BENCHMARK("gem: receive a 64-byte frame", n) { receive(n, 64); }
BENCHMARK("gem: receive a 1514-byte frame", n) { receive(n, 1514); }
BENCHMARK("gem: transmit a 64-byte frame and reclaim", n) { transmit(n, 64); }

VTR_BENCH_MAIN
