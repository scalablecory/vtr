// The per-transaction cost of the SPI machinery: the request check, a slot, the queue
// and the completion through the simulated controller (its time is virtual, so the number
// is the code's cost, not a bus's), and the word helpers a driver uses on its buffer.
#include <array>
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/spi/sim.hpp>

namespace spi = vtr::spi;

namespace {
struct echo final : spi::sim::target {
  std::uint32_t exchange(std::uint32_t mosi) noexcept override { return mosi; }
};

vtr::task<void> loop(spi::sim::controller<1>::device& d, vtr::buffer_pool& pool, std::uint64_t n,
                     std::uint64_t& sum) {
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease l = pool.try_acquire();
    l.append(4)[0] = static_cast<std::byte>(i);
    auto c = co_await d.transfer(std::move(l), spi::message::write_read(1, 3));
    sum += c.transferred;
  }
}
} // namespace

BENCHMARK("spi: transaction through the simulated controller, 1 out 3 in", n) {
  spi::sim::controller<1> bus;
  echo t;
  bus.connect(0, &t);
  vtr::fixed_buffer_pool<64, 2> pool;
  auto d = bus.attach({.chip_select = 0, .max_hz = 10'000'000});
  std::uint64_t sum = 0;
  vtr::start_detached(loop(*d, pool, n, sum));
  while (bus.in_flight() != 0)
    if (!bus.poll())
      bus.advance_to(bus.next_due());
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("spi: check() of a two-segment message", n) {
  const spi::device_config c{.max_hz = 1};
  std::uint64_t ok = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(i);
    ok += spi::check(c, 4 + static_cast<std::uint32_t>(i & 1), spi::message::write_read(1, 3))
              .has_value();
  }
  vtr::bench::do_not_optimize(ok);
}

BENCHMARK("spi: load and store a 12-bit word", n) {
  std::array<std::byte, 64> b{};
  std::uint32_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto at = static_cast<std::uint32_t>(i & 31);
    spi::store_word(b, at, 12, static_cast<std::uint32_t>(i));
    acc += spi::load_word(b, at, 12);
  }
  vtr::bench::do_not_optimize(acc);
}

VTR_BENCH_MAIN
