// Typed register access should cost what the hand-written volatile access costs: a field
// set through block<mmio_bus> against the same read-mask-or-write written by hand, on
// ordinary memory (the bus cost of real MMIO is the device's, not this code's).
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/regs/regs.hpp>

using namespace vtr;
using namespace vtr::regs;

namespace {
struct ctrl : reg<0x10, std::uint32_t, access::rw> {
  using rate = field<ctrl, 4, 3>;
  using error = field<ctrl, 8, 1, access::w1c>;
  using fields = field_list<rate, error>;
};
alignas(64) volatile std::uint32_t mem[16];
} // namespace

BENCHMARK("regs: set a 3-bit field (typed, mmio_bus)", n) {
  block b(mmio_bus<>(static_cast<volatile void*>(mem)));
  for (std::uint64_t i = 0; i < n; ++i)
    b.set<ctrl::rate>(static_cast<std::uint32_t>(i & 7));
}

BENCHMARK("regs: set a 3-bit field (hand-written volatile)", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::uint32_t v = mem[4];
    mem[4] = (v & ~0x170u) | (static_cast<std::uint32_t>(i & 7) << 4);
  }
}

VTR_BENCH_MAIN
