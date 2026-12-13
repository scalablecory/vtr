// The cost the binding adds to a transfer: a device binding forwards to its controller
// with its configuration, against calling the controller directly. The controller here
// copies bytes and does nothing else (a real bus's cost is the wire's).
#include <array>
#include <cstdint>
#include <span>
#include <vtr/bench/bench.hpp>
#include <vtr/serial_bus/serial_bus.hpp>

using namespace vtr::serial_bus;

namespace {
struct null_spi {
  std::uint32_t sum = 0;
  bus_result<void> transfer(const spi_config& c, std::span<const std::uint8_t> w,
                            std::span<std::uint8_t> r) noexcept {
    for (const std::uint8_t b : w)
      sum += b + c.chip_select;
    for (auto& b : r)
      b = static_cast<std::uint8_t>(sum);
    return {};
  }
};
struct null_i2c {
  std::uint32_t sum = 0;
  bus_result<void> write_read(std::uint8_t a, std::span<const std::uint8_t> w,
                              std::span<std::uint8_t> r) noexcept {
    for (const std::uint8_t b : w)
      sum += b + a;
    for (auto& b : r)
      b = static_cast<std::uint8_t>(sum);
    return {};
  }
};
} // namespace

BENCHMARK("serial_bus: spi_device transfer, 2 bytes out", n) {
  null_spi c;
  spi_device d(c, spi_config{1, spi_mode::mode0, 1'000'000});
  std::array<std::uint8_t, 2> w{};
  for (std::uint64_t i = 0; i < n; ++i) {
    w[0] = static_cast<std::uint8_t>(i);
    (void)d.transfer(w, {});
  }
  vtr::bench::do_not_optimize(c.sum);
}

BENCHMARK("serial_bus: spi controller called directly, 2 bytes out", n) {
  null_spi c;
  const spi_config cfg{1, spi_mode::mode0, 1'000'000};
  std::array<std::uint8_t, 2> w{};
  for (std::uint64_t i = 0; i < n; ++i) {
    w[0] = static_cast<std::uint8_t>(i);
    (void)c.transfer(cfg, w, {});
  }
  vtr::bench::do_not_optimize(c.sum);
}

BENCHMARK("serial_bus: i2c_device write_read, 1 out 2 in", n) {
  null_i2c c;
  i2c_device d(c, 0x48);
  std::array<std::uint8_t, 1> w{};
  std::array<std::uint8_t, 2> r{};
  for (std::uint64_t i = 0; i < n; ++i) {
    w[0] = static_cast<std::uint8_t>(i);
    (void)d.write_read(w, r);
  }
  vtr::bench::do_not_optimize(c.sum);
  vtr::bench::do_not_optimize(r[0]);
}

VTR_BENCH_MAIN
