// The per-interrupt and per-character paths on the host, over a bus that answers at once:
// one take_pending entry (acknowledge, dispatch, end), an SGI, a PL011 put.
#include <cstdint>
#include <vtr/arm/gicv2.hpp>
#include <vtr/arm/pl011.hpp>
#include <vtr/bench/bench.hpp>

namespace {
// IAR reads give `next`, then spurious; FR reads say "room"; writes land in `last`.
struct fast_bus {
  std::uint32_t* next;
  std::uint32_t* last;
  template <vtr::regs::word T>
  T read(std::uint32_t off) const noexcept {
    if (off == vtr::arm::gic::c::iar::offset) {
      const std::uint32_t v = *next;
      *next = vtr::arm::gic::spurious;
      return static_cast<T>(v);
    }
    return 0;
  }
  template <vtr::regs::word T>
  void write(std::uint32_t, T v) const noexcept {
    *last = static_cast<std::uint32_t>(v);
  }
};
} // namespace

BENCHMARK("arm: gicv2 take_pending, one SPI", n) {
  std::uint32_t next = 0, last = 0, lines = 0;
  vtr::arm::gic::gicv2<fast_bus, fast_bus> g(fast_bus{&next, &last}, fast_bus{&next, &last});
  vtr::arm::gic::taken counts;
  for (std::uint64_t i = 0; i < n; ++i) {
    next = 48 + static_cast<std::uint32_t>(i % 8);
    vtr::arm::gic::take_pending(
        g, 27, 48, 8, counts, [] {}, [&](std::uint32_t l) { lines += l; },
        [](std::uint32_t) { return false; });
  }
  vtr::bench::do_not_optimize(lines);
  vtr::bench::do_not_optimize(counts.device);
}

BENCHMARK("arm: gicv2 send_sgi", n) {
  std::uint32_t next = 0, last = 0;
  vtr::arm::gic::gicv2<fast_bus, fast_bus> g(fast_bus{&next, &last}, fast_bus{&next, &last});
  for (std::uint64_t i = 0; i < n; ++i)
    (void)g.send_sgi(0, static_cast<std::uint8_t>(1u << (i % 4)));
  vtr::bench::do_not_optimize(last);
}

BENCHMARK("arm: pl011 put", n) {
  std::uint32_t next = 0, last = 0;
  vtr::arm::pl011::uart<fast_bus> u(fast_bus{&next, &last});
  for (std::uint64_t i = 0; i < n; ++i)
    (void)u.put(static_cast<char>(i));
  vtr::bench::do_not_optimize(last);
}

VTR_BENCH_MAIN
