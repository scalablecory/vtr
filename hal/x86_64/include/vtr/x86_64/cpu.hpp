// x86-64 instructions used by the machine setup, the platform and drivers on it.
#pragma once

#include <cstdint>

namespace vtr::x86_64::cpu {

inline void outb(std::uint16_t port, std::uint8_t v) noexcept {
  asm volatile("outb %0, %1" ::"a"(v), "Nd"(port));
}
inline std::uint8_t inb(std::uint16_t port) noexcept {
  std::uint8_t v;
  asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}
inline void outl(std::uint16_t port, std::uint32_t v) noexcept {
  asm volatile("outl %0, %1" ::"a"(v), "Nd"(port));
}
inline std::uint32_t inl(std::uint16_t port) noexcept {
  std::uint32_t v;
  asm volatile("inl %1, %0" : "=a"(v) : "Nd"(port));
  return v;
}
inline std::uint64_t rdtsc() noexcept {
  std::uint32_t lo, hi;
  asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
  return (std::uint64_t{hi} << 32) | lo;
}
inline std::uint64_t rdmsr(std::uint32_t msr) noexcept {
  std::uint32_t lo, hi;
  asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
  return (std::uint64_t{hi} << 32) | lo;
}
inline void wrmsr(std::uint32_t msr, std::uint64_t v) noexcept {
  asm volatile("wrmsr" ::"c"(msr), "a"(static_cast<std::uint32_t>(v)),
               "d"(static_cast<std::uint32_t>(v >> 32))
               : "memory");
}
struct cpuid_result {
  std::uint32_t eax, ebx, ecx, edx;
};
inline cpuid_result cpuid(std::uint32_t leaf, std::uint32_t sub = 0) noexcept {
  cpuid_result r;
  asm volatile("cpuid" : "=a"(r.eax), "=b"(r.ebx), "=c"(r.ecx), "=d"(r.edx) : "a"(leaf), "c"(sub));
  return r;
}
inline void cli() noexcept { asm volatile("cli" ::: "memory"); }
inline void sti() noexcept { asm volatile("sti" ::: "memory"); }
// Enables interrupts and halts atomically (the instruction after sti runs before any
// interrupt is taken).
inline void sti_hlt() noexcept { asm volatile("sti; hlt" ::: "memory"); }
inline std::uint64_t read_cr2() noexcept {
  std::uint64_t v;
  asm volatile("mov %%cr2, %0" : "=r"(v));
  return v;
}
inline void pause() noexcept { asm volatile("pause"); }

} // namespace vtr::x86_64::cpu
