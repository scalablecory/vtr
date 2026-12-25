// e1000 driver costs per frame against the register models (testing/sim_nic.hpp, transmitted
// frames not recorded): receive (the model fills the buffer at RDH and writes the
// descriptor back, the driver completes the receive, posts the fresh lease and writes RDT,
// and on the 82574L re-arms the interrupt mask) and transmit (post, TDT, the model sends
// and writes DD back, reclaim on the next poll). The model's own work (its register
// lookups, the memcpy into the receive buffer, the mapping checks) is included.
#include <vtr/bench/bench.hpp>
#include <vtr/e1000/testing/sim_nic.hpp>

using namespace vtr;

namespace {
template <class Chip>
struct fixture {
  using model = e1000::testing::sim_nic<Chip>;
  using driver = e1000::nic_device<typename model::space::bus_type, e1000::testing::host_dma, Chip>;
  alignas(128) static inline std::byte rings[driver::memory_needed(256, 256)];
  e1000::testing::host_dma dma;
  model dev{dma, [] {
              typename model::options o;
              o.record_tx = false;
              return o;
            }()};
  fixed_buffer_pool<2048, 512> pool;
  driver drv;
  fixture() {
    if (!drv.init(dev.bus(), dma, rings, pool, e1000::nic_config{}))
      __builtin_trap();
  }
};

template <class Chip>
void receive(std::uint64_t n, std::size_t size) {
  fixture<Chip> f;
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

template <class Chip>
void transmit(std::uint64_t n, std::size_t size) {
  fixture<Chip> f;
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = f.pool.try_acquire();
    l.append(static_cast<std::uint32_t>(size));
    if (!f.drv.try_transmit(std::move(l)))
      __builtin_trap();
    f.drv.poll(); // reclaims the completed descriptor
  }
}
} // namespace

BENCHMARK("e1000e: receive a 64-byte frame", n) { receive<e1000::e1000e_chip>(n, 64); }
BENCHMARK("e1000e: receive a 1514-byte frame", n) { receive<e1000::e1000e_chip>(n, 1514); }
BENCHMARK("e1000e: transmit a 64-byte frame and reclaim", n) {
  transmit<e1000::e1000e_chip>(n, 64);
}
BENCHMARK("igb: receive a 64-byte frame", n) { receive<e1000::igb_chip>(n, 64); }
BENCHMARK("igb: receive a 1514-byte frame", n) { receive<e1000::igb_chip>(n, 1514); }
BENCHMARK("igb: transmit a 64-byte frame and reclaim", n) { transmit<e1000::igb_chip>(n, 64); }

VTR_BENCH_MAIN
