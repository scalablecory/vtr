// The clock read's driver path on the host: mtime's two words read and checked over a
// bus that answers at once, and ticks to nanoseconds by the 32-bit-half product an RV32
// uses (no 128-bit integer there). On the target the clock read adds three uncached
// register reads to these.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/riscv/mtimer.hpp>
#include <vtr/time/tick_scale.hpp>

namespace {
// A bus whose mtime advances on every read of the low word.
struct counter_bus {
  std::uint64_t* t;
  template <vtr::regs::word T>
  T read(std::uint32_t off) const noexcept {
    if (off == 0)
      return static_cast<T>(++*t);
    return static_cast<T>(*t >> 32);
  }
  template <vtr::regs::word T>
  void write(std::uint32_t, T) const noexcept {}
};
} // namespace

BENCHMARK("riscv: mtime read as two words", n) {
  std::uint64_t t = 0xfffff000u, sum = 0;
  vtr::regs::block<counter_bus> b(counter_bus{&t});
  for (std::uint64_t i = 0; i < n; ++i)
    sum += vtr::riscv::mtimer::read_time(b);
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("riscv: ticks to ns, 32-bit-half product", n) {
  constexpr auto s = vtr::time::tick_scale::from_hz(10'000'000);
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += vtr::time::detail::mul_shift32_portable(i * 0x9e3779b97f4au, s.ns_mult);
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
