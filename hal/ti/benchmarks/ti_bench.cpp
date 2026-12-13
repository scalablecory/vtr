// The drivers' own cost per operation over a bus that answers at once (the wire's time is
// the bus's): a DAC8830 write, a TMP117 read of the temperature register.
#include <array>
#include <cstdint>
#include <span>
#include <vtr/bench/bench.hpp>
#include <vtr/ti/dac8830.hpp>
#include <vtr/ti/tmp117.hpp>

namespace sb = vtr::serial_bus;

namespace {
struct fast_spi {
  std::uint32_t sum = 0;
  sb::bus_result<void> transfer(std::span<const std::uint8_t> w, std::span<std::uint8_t>) noexcept {
    for (const std::uint8_t b : w)
      sum += b;
    return {};
  }
};
struct fast_i2c {
  std::uint8_t t = 0;
  sb::bus_result<void> write_read(std::span<const std::uint8_t>,
                                  std::span<std::uint8_t> r) noexcept {
    if (r.size() == 2) {
      r[0] = 0x0C;
      r[1] = t++;
    }
    return {};
  }
  sb::bus_result<void> write(std::span<const std::uint8_t> w) noexcept { return write_read(w, {}); }
  sb::bus_result<void> read(std::span<std::uint8_t> r) noexcept { return write_read({}, r); }
};
struct no_delay {
  void wait_us(std::uint32_t) noexcept {}
};
} // namespace

BENCHMARK("ti: dac8830 write", n) {
  fast_spi bus;
  vtr::ti::dac8830::dac<fast_spi> d(bus);
  for (std::uint64_t i = 0; i < n; ++i)
    (void)d.write(static_cast<std::uint16_t>(i));
  vtr::bench::do_not_optimize(bus.sum);
}

BENCHMARK("ti: tmp117 read", n) {
  fast_i2c bus;
  no_delay delay;
  vtr::ti::tmp117::sensor<fast_i2c, no_delay> s(bus, delay);
  std::int32_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += s.read()->raw;
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
