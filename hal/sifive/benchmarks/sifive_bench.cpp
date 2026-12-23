// What a transaction costs the processor beside the bus: the SPI controller over registers
// that answer at once (each frame is back as soon as it is written). On a chip each register
// access adds a device access.
#include <array>
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sifive/spi.hpp>

namespace {

struct still_clock {
  [[nodiscard]] vtr::time::instant now() const noexcept { return {}; }
};

// The frames written and not yet read.
struct echo_bus {
  std::uint32_t* waiting;
  template <vtr::regs::word T>
  T read(std::uint32_t offset) const noexcept {
    if (offset != vtr::sifive::spi_regs::rxdata)
      return 0;
    if (*waiting == 0)
      return static_cast<T>(vtr::sifive::spi_regs::data_flag);
    --*waiting;
    return 0x5a;
  }
  template <vtr::regs::word T>
  void write(std::uint32_t offset, T) const noexcept {
    *waiting += offset == vtr::sifive::spi_regs::txdata ? 1u : 0u;
  }
};

using controller = vtr::sifive::spi_controller<echo_bus, still_clock>;

vtr::task<void> reads(controller::device& part, vtr::buffer_pool& pool, std::uint32_t bytes,
                      std::uint64_t count) {
  vtr::lease buffer = pool.try_acquire();
  buffer.append(4 + bytes);
  for (std::uint64_t i = 0; i < count; ++i) {
    vtr::spi::completion done =
        co_await part.transfer(std::move(buffer), vtr::spi::message::write_read(4, bytes));
    vtr::bench::do_not_optimize(done.transferred);
    buffer = std::move(done.buffer);
  }
}

void run(std::uint32_t bytes, std::uint64_t count) {
  std::uint32_t waiting = 0;
  still_clock clock;
  controller bus(echo_bus{&waiting}, clock, {.input_hz = 500'000'000});
  auto part = bus.attach({.max_hz = 50'000'000});
  vtr::fixed_buffer_pool<512, 1> pool;
  vtr::start_detached(reads(*part, pool, bytes, count));
  while (bus.in_flight() > 0)
    bus.poll();
}

} // namespace

BENCHMARK("sifive spi: a command of 4 bytes and 4 read", n) { run(4, n); }
BENCHMARK("sifive spi: a command of 4 bytes and 256 read", n) { run(256, n); }

VTR_BENCH_MAIN
