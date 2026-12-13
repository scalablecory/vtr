// The driver's cost per drained result, over a bus that answers at once (the SPI wire's
// time, 25 bytes at the bus clock, is the bus's): a drain of four channels with one
// result each, and a single-channel read.
#include <cstdint>
#include <span>
#include <vtr/bench/bench.hpp>
#include <vtr/sciosense/as6500.hpp>

namespace sb = vtr::serial_bus;
namespace a = vtr::sciosense::as6500;

namespace {
// Every other burst holds a result on each channel; the ones between read empty.
struct fast_spi {
  std::uint32_t n = 0;
  sb::bus_result<void> transfer(std::span<const std::uint8_t>, std::span<std::uint8_t> r) noexcept {
    const bool empty = (n++ & 1) != 0;
    for (std::size_t i = 0; i < r.size(); ++i)
      r[i] = empty ? 0xFF : static_cast<std::uint8_t>(i % 6 == 3 ? 0x00 : n + i);
    return {};
  }
};
struct no_delay {
  void wait_us(std::uint32_t) noexcept {}
};
} // namespace

BENCHMARK("sciosense: as6500 drain, 4 results", n) {
  fast_spi bus;
  no_delay d;
  a::tdc<fast_spi, no_delay> t(bus, d);
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    (void)t.drain([&](unsigned ch, vtr::gpsdo::tdc_raw x) { sum += ch + x.stop; });
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("sciosense: as6500 read_channel", n) {
  fast_spi bus;
  no_delay d;
  a::tdc<fast_spi, no_delay> t(bus, d);
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    if (const auto x = t.read_channel(1 + static_cast<unsigned>(i & 3)))
      sum += x->stop;
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
