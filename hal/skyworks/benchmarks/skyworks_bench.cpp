// The driver's own cost over a bus that answers at once (at 400 kHz the wire takes about
// 23 us per byte, which dominates on a board): a register list of 400 writes in runs on
// pages 1 to 0xA, and one DCO step (the look at the chip, numerator and update).
#include <array>
#include <cstdint>
#include <span>
#include <vtr/bench/bench.hpp>
#include <vtr/skyworks/si534x.hpp>

namespace sb = vtr::serial_bus;
namespace s = vtr::skyworks::si534x;

namespace {
// Answers DEVICE_READY with 0x0F and the identity block with an Si5340B, rev D.
struct fast_i2c {
  std::uint64_t bytes = 0;
  std::uint8_t addr = 0;
  sb::bus_result<void> write_read(std::span<const std::uint8_t> w,
                                  std::span<std::uint8_t> r) noexcept {
    bytes += w.size() + r.size();
    if (!w.empty())
      addr = w[0];
    constexpr std::array<std::uint8_t, 4> id{0x40, 0x53, 1, 2};
    for (std::size_t i = 0; i < r.size(); ++i)
      r[i] = addr == 0xFE ? 0x0F : addr == 0x02 && i < 4 ? id[i] : 0;
    return {};
  }
  sb::bus_result<void> write(std::span<const std::uint8_t> w) noexcept { return write_read(w, {}); }
  sb::bus_result<void> read(std::span<std::uint8_t> r) noexcept { return write_read({}, r); }
};
struct no_delay {
  void wait_us(std::uint32_t) noexcept {}
};

constexpr std::array<s::reg_write, 400> make_list() {
  std::array<s::reg_write, 400> l{};
  for (std::size_t i = 0; i < l.size(); ++i)
    l[i] = {static_cast<std::uint16_t>((1 + i / 40) << 8 | ((i % 40) / 8 * 0x20 + i % 8)),
            static_cast<std::uint8_t>(i)};
  return l;
}
constexpr auto list = make_list();
} // namespace

BENCHMARK("skyworks: si534x bring-up steps with a 400-write list", n) {
  fast_i2c bus;
  no_delay d;
  for (std::uint64_t i = 0; i < n; ++i) {
    s::synth<fast_i2c, no_delay> syn(bus, d);
    (void)syn.wait_ready();
    (void)syn.identify();
    (void)syn.preamble();
    (void)syn.write_registers(list);
  }
  vtr::bench::do_not_optimize(bus.bytes);
}

BENCHMARK("skyworks: si534x write_numerator (DCO step)", n) {
  fast_i2c bus;
  no_delay d;
  s::synth<fast_i2c, no_delay> syn(bus, d);
  (void)syn.wait_ready();
  (void)syn.identify();
  for (std::uint64_t i = 0; i < n; ++i)
    (void)syn.write_numerator(0, (std::uint64_t{700} << 31) + (i & 0xFFFF));
  vtr::bench::do_not_optimize(bus.bytes);
}

VTR_BENCH_MAIN
