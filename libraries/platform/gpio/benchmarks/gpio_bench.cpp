// The cost of a pin access through mmio_pin, static against run-time index, over a bus
// that stores into ordinary memory (a register file stand-in, so the number is the code's
// cost, not a device's), and of an edge's way through the latch to a waiting task.
#include <array>
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>

namespace gpio = vtr::gpio;

namespace {
std::array<std::uint32_t, 32> regfile{};
struct memory_bus {
  template <class T>
  T read(std::uint32_t off) const noexcept {
    return static_cast<T>(*reinterpret_cast<volatile std::uint32_t*>(
        reinterpret_cast<std::byte*>(regfile.data()) + off));
  }
  template <class T>
  void write(std::uint32_t off, T v) const noexcept {
    *reinterpret_cast<volatile T*>(reinterpret_cast<std::byte*>(regfile.data()) + off) = v;
  }
};
struct layout {
  static constexpr std::uint32_t level = 0x34, set = 0x1c, clear = 0x28, toggle = 0x40,
                                 stride = 4;
};

vtr::task<void> waiter(gpio::edge_latch& l, std::uint64_t n, std::uint64_t& got) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto ev = co_await gpio::edge_awaiter(l, {});
    if (ev)
      got += ev->count;
  }
}
} // namespace

BENCHMARK("gpio: static pin write (set/clear)", n) {
  gpio::mmio_pin<memory_bus, layout, gpio::static_index<17>> p({}, {});
  for (std::uint64_t i = 0; i < n; ++i)
    p.write((i & 1) != 0);
  vtr::bench::do_not_optimize(regfile[7]);
}

BENCHMARK("gpio: run-time pin write (set/clear)", n) {
  gpio::mmio_pin<memory_bus, layout, gpio::dynamic_index> p({}, {17});
  vtr::bench::do_not_optimize(p);
  for (std::uint64_t i = 0; i < n; ++i)
    p.write((i & 1) != 0);
  vtr::bench::do_not_optimize(regfile[7]);
}

BENCHMARK("gpio: edge delivered and a waiting task resumed", n) {
  gpio::edge_latch l;
  l.arm(gpio::edge::both);
  std::uint64_t got = 0;
  vtr::start_detached(waiter(l, n, got));
  for (std::uint64_t i = 0; i < n; ++i) {
    l.deliver(gpio::edge::rising);
    l.service();
  }
  vtr::bench::do_not_optimize(got);
}

VTR_BENCH_MAIN
