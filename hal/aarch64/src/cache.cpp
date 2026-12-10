// Data cache maintenance by virtual address (decision 0039: the non-coherent DMA domain's
// clean and invalidate; start_cores' clean for cores that start with caches off). Its own
// file, so an image that uses neither links none of it.
#include <cstddef>
#include <cstdint>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/aarch64/cpu.hpp>

namespace vtr::aarch64 {
namespace {
// The smallest data cache line (CTR_EL0.DminLine, in words), so no line is skipped.
std::uint64_t dcache_line() noexcept {
  return std::uint64_t{4} << ((VTR_AARCH64_MRS("ctr_el0") >> 16) & 0xf);
}
} // namespace

void clean_dcache(const void* p, std::size_t n) noexcept {
  const std::uint64_t line = dcache_line();
  auto a = reinterpret_cast<std::uint64_t>(p) & ~(line - 1);
  const auto end = reinterpret_cast<std::uint64_t>(p) + n;
  for (; a < end; a += line)
    asm volatile("dc cvac, %0" ::"r"(a) : "memory");
  cpu::dsb_sy();
}

void clean_invalidate_dcache(const void* p, std::size_t n) noexcept {
  const std::uint64_t line = dcache_line();
  auto a = reinterpret_cast<std::uint64_t>(p) & ~(line - 1);
  const auto end = reinterpret_cast<std::uint64_t>(p) + n;
  for (; a < end; a += line)
    asm volatile("dc civac, %0" ::"r"(a) : "memory");
  cpu::dsb_sy();
}

} // namespace vtr::aarch64
