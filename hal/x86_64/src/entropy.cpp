// RDSEED and RDRAND: unprivileged, so this file is also built for the host tests.
#include <atomic>
#include <cstdint>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::x86_64 {

// CPUID once, not on every fill: under a hypervisor each CPUID is a VM exit, and fill()
// asked three times per call. The answer cannot change, so cores racing to store it store
// the same value (relaxed: a plain mov on x86-64).
namespace {
constexpr std::uint8_t probed = 1, seed_bit = 2, rand_bit = 4;
std::uint8_t features = 0;
std::uint8_t probe() noexcept {
  std::atomic_ref<std::uint8_t> f(features);
  std::uint8_t v = f.load(std::memory_order_relaxed);
  if (!v) {
    v = probed;
    if (cpu::cpuid(0).eax >= 7 && (cpu::cpuid(7, 0).ebx & (1u << 18)))
      v |= seed_bit;
    if (cpu::cpuid(1).ecx & (1u << 30))
      v |= rand_bit;
    f.store(v, std::memory_order_relaxed);
  }
  return v;
}
} // namespace

bool x86_rng::has_seed() noexcept { return (probe() & seed_bit) != 0; }
bool x86_rng::has_rand() noexcept { return (probe() & rand_bit) != 0; }

// %0 is written before %1 is: early-clobber, or the compiler may put %0 in the register
// that addresses %1 when %1 is in memory (an ASan build of the host test crashed so).
bool x86_rng::seed(std::uint64_t& v) noexcept {
  unsigned char ok;
  asm volatile("rdseed %0; setc %1" : "=&r"(v), "=qm"(ok) : : "cc");
  return ok != 0;
}
bool x86_rng::rand(std::uint64_t& v) noexcept {
  unsigned char ok;
  asm volatile("rdrand %0; setc %1" : "=&r"(v), "=qm"(ok) : : "cc");
  return ok != 0;
}
void x86_rng::pause() noexcept { asm volatile("pause"); }

} // namespace vtr::x86_64
