// The per-transaction cost of the I2C machinery: the request check, a slot, the queue,
// the target calls and the completion through the simulated controller (its time is
// virtual, so the number is the code's cost, not a bus's).
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace i2c = vtr::i2c;

namespace {
struct reg final : i2c::sim::target {
  std::uint8_t v = 0;
  bool start(bool) noexcept override { return true; }
  bool write(std::uint8_t b) noexcept override {
    v = b;
    return true;
  }
  std::uint8_t read(bool) noexcept override { return v++; }
};

vtr::task<void> loop(i2c::sim::controller<1>::device& d, vtr::buffer_pool& pool, std::uint64_t n,
                     std::uint64_t& sum) {
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease l = pool.try_acquire();
    l.append(3)[0] = static_cast<std::byte>(i);
    auto c = co_await d.transfer(std::move(l), i2c::message::write_read(1, 2));
    sum += c.transferred;
  }
}

vtr::task<void> registers(i2c::chip auto& chip, std::uint64_t n, std::uint64_t& sum) {
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto got = co_await i2c::read_register<2>(chip, static_cast<std::uint8_t>(i));
    sum += got ? std::to_integer<unsigned>((*got)[1]) : 0;
  }
}
} // namespace

BENCHMARK("i2c: register read through the simulated controller, 1 out 2 in", n) {
  i2c::sim::controller<1> bus;
  reg t;
  bus.connect(i2c::address::seven(0x50), t);
  vtr::fixed_buffer_pool<64, 2> pool;
  auto d = bus.attach({i2c::address::seven(0x50), 400'000});
  std::uint64_t sum = 0;
  vtr::start_detached(loop(*d, pool, n, sum));
  while (bus.in_flight() != 0)
    if (!bus.poll())
      bus.advance_to(bus.next_due());
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("i2c: the same register with read_register", n) {
  i2c::sim::controller<1> bus;
  reg t;
  bus.connect(i2c::address::seven(0x50), t);
  vtr::fixed_buffer_pool<64, 2> pool;
  auto chip = i2c::chip_at(bus, pool, 0x50, 400'000);
  std::uint64_t sum = 0;
  vtr::start_detached(registers(*chip, n, sum));
  while (bus.in_flight() != 0)
    if (!bus.poll())
      bus.advance_to(bus.next_due());
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("i2c: check() of a register read", n) {
  std::uint64_t ok = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(i);
    ok += i2c::check(3 + static_cast<std::uint32_t>(i & 1), i2c::message::write_read(1, 2))
              .has_value();
  }
  vtr::bench::do_not_optimize(ok);
}

VTR_BENCH_MAIN
