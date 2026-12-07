#include <vtr/platform/cpu.hpp>
#include <vtr/platform/platform.hpp>

namespace vtr::platform {

bool x86_rng::has_seed() noexcept {
  return cpu::cpuid(0).eax >= 7 && (cpu::cpuid(7, 0).ebx & (1u << 18)) != 0;
}
bool x86_rng::has_rand() noexcept { return (cpu::cpuid(1).ecx & (1u << 30)) != 0; }

bool x86_rng::seed(std::uint64_t& v) noexcept {
  unsigned char ok;
  asm volatile("rdseed %0; setc %1" : "=r"(v), "=qm"(ok) : : "cc");
  return ok != 0;
}
bool x86_rng::rand(std::uint64_t& v) noexcept {
  unsigned char ok;
  asm volatile("rdrand %0; setc %1" : "=r"(v), "=qm"(ok) : : "cc");
  return ok != 0;
}
void x86_rng::pause() noexcept { asm volatile("pause"); }

} // namespace vtr::platform
