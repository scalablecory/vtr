// The concepts select a backend statically: a call through a constrained generic should cost
// the same as the direct call (no indirection, no vtable).
#include <vtr/bench/bench.hpp>
#include <vtr/machine/machine.hpp>

using namespace vtr;

namespace {
struct no_sink {};
struct lines64 {
  [[nodiscard]] unsigned lines() const noexcept { return 64; }
  [[nodiscard]] machine::msi_message message_for(unsigned line) const noexcept {
    return {vtr::dma_addr{0xfee00000}, 48 + line};
  }
  void set_sink(no_sink*) noexcept {}
};

template <machine::interrupt_lines<no_sink> I>
std::uint64_t sum_generic(const I& lines) noexcept {
  std::uint64_t acc = 0;
  for (unsigned i = 0; i < lines.lines(); ++i)
    acc += lines.message_for(i).data;
  return acc;
}

std::uint64_t sum_direct(const lines64& lines) noexcept {
  std::uint64_t acc = 0;
  for (unsigned i = 0; i < 64; ++i)
    acc += lines.message_for(i).data;
  return acc;
}
} // namespace

BENCHMARK("machine: 64 MSI messages through interrupt_lines (generic)", n) {
  lines64 l;
  std::uint64_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(l);
    acc += sum_generic(l);
  }
  bench::do_not_optimize(acc);
}

BENCHMARK("machine: 64 MSI messages, direct calls", n) {
  lines64 l;
  std::uint64_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(l);
    acc += sum_direct(l);
  }
  bench::do_not_optimize(acc);
}

VTR_BENCH_MAIN
