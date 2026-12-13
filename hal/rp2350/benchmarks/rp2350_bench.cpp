// The drivers' per-event paths on the host, over a bus that answers at once: the 64-bit
// timer read, a GPIO write and the conversion of an edge capture. On the chip each register access
// adds an APB or SIO access (SIO is single-cycle, the APB at least three, datasheet 2.1.4); these
// numbers are the driver's own cost.
#include <array>
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/pio_programs.hpp>
#include <vtr/rp2350/timer.hpp>

namespace {
// Registers as a plain array; TIMERAWL advances on each read.
struct array_bus {
  std::uint32_t* r;
  template <vtr::regs::word T>
  T read(std::uint32_t off) const noexcept {
    if (off == vtr::rp2350::timer_regs::timerawl::offset)
      return static_cast<T>(++r[off / 4]);
    return static_cast<T>(r[(off & 0xfff) / 4]);
  }
  template <vtr::regs::word T>
  void write(std::uint32_t off, T v) const noexcept {
    r[(off & 0xfff) / 4] = static_cast<std::uint32_t>(v);
  }
};
} // namespace

BENCHMARK("rp2350: timer 64-bit count", n) {
  std::array<std::uint32_t, 0x400> regs{};
  vtr::rp2350::timer<array_bus> t(array_bus{regs.data()});
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += t.count();
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("rp2350: gpio write (SIO set/clear)", n) {
  std::array<std::uint32_t, 0x400> io{}, pads{}, sio{};
  vtr::rp2350::gpio<array_bus> g(
      {array_bus{io.data()}, array_bus{pads.data()}, array_bus{sio.data()}});
  for (std::uint64_t i = 0; i < n; ++i)
    g.write(static_cast<unsigned>(i % 48), (i & 1) != 0);
  vtr::bench::do_not_optimize(sio[4]);
}

BENCHMARK("rp2350: edge capture word to 64-bit cycle", n) {
  std::uint64_t sum = 0, now = 1'000'000'000'000ull;
  for (std::uint64_t i = 0; i < n; ++i) {
    sum +=
        vtr::rp2350::pio::edge_capture::resolve(static_cast<std::uint32_t>(i * 2654435761u), now);
    now += 150;
  }
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
