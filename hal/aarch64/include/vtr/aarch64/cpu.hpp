// AArch64 instructions and system registers the machine code uses (Arm ARM, DDI 0487).
// Header-only and free of library headers, so the interrupt entry can include it.
#pragma once

#include <cstdint>

namespace vtr::aarch64::cpu {

#define VTR_AARCH64_MRS(name)                                                                      \
  [] {                                                                                             \
    std::uint64_t v_;                                                                              \
    asm volatile("mrs %0, " name : "=r"(v_));                                                      \
    return v_;                                                                                     \
  }()
#define VTR_AARCH64_MSR(name, value)                                                               \
  asm volatile("msr " name ", %0" ::"r"(std::uint64_t(value)) : "memory")

inline void isb() noexcept { asm volatile("isb" ::: "memory"); }
inline void dsb_sy() noexcept { asm volatile("dsb sy" ::: "memory"); }
inline void dsb_ish() noexcept { asm volatile("dsb ish" ::: "memory"); }
inline void dsb_ishst() noexcept { asm volatile("dsb ishst" ::: "memory"); }
inline void dmb_sy() noexcept { asm volatile("dmb sy" ::: "memory"); }
inline void wfi() noexcept { asm volatile("wfi" ::: "memory"); }
// A spin-wait hint.
inline void pause() noexcept { asm volatile("yield"); }

// Interrupt masks (PSTATE.DAIF): I is bit 1 of the DAIFSet/DAIFClr immediate.
inline void irq_disable() noexcept { asm volatile("msr daifset, #2" ::: "memory"); }
inline void irq_enable() noexcept { asm volatile("msr daifclr, #2" ::: "memory"); }
inline bool irq_enabled() noexcept { return (VTR_AARCH64_MRS("daif") & (1u << 7)) == 0; }

inline unsigned current_el() noexcept {
  return static_cast<unsigned>((VTR_AARCH64_MRS("CurrentEL") >> 2) & 3);
}

// The generic timer's virtual count (CNTVCT_EL0); the isb orders the read after what came
// before, as the Arm ARM requires for a timestamp.
inline std::uint64_t counter() noexcept {
  isb();
  return VTR_AARCH64_MRS("cntvct_el0");
}
inline std::uint64_t counter_hz() noexcept { return VTR_AARCH64_MRS("cntfrq_el0") & 0xffffffffu; }

// The virtual timer (CNTV): compare value and control (ENABLE bit 0, IMASK bit 1,
// ISTATUS bit 2).
inline void timer_set_compare(std::uint64_t cval) noexcept {
  VTR_AARCH64_MSR("cntv_cval_el0", cval);
}
inline void timer_control(std::uint64_t ctl) noexcept {
  VTR_AARCH64_MSR("cntv_ctl_el0", ctl);
  isb();
}
inline constexpr std::uint64_t timer_enable = 1, timer_imask = 2, timer_istatus = 4;

// FEAT_RNG (ID_AA64ISAR0_EL1.RNDR, bits 63:60): RNDR is a DRBG output reseeded at an
// implementation-defined rate, RNDRRS one reseeded immediately before. Both set NZCV to
// 0b0100 (Z) and return 0 when no number was available in a reasonable time.
inline bool has_rndr() noexcept { return (VTR_AARCH64_MRS("id_aa64isar0_el1") >> 60) != 0; }
inline bool rndr(std::uint64_t& v) noexcept {
  std::uint64_t ok;
  asm volatile("mrs %0, s3_3_c2_c4_0\n\tcset %1, ne" : "=r"(v), "=r"(ok) : : "cc");
  return ok != 0;
}
inline bool rndrrs(std::uint64_t& v) noexcept {
  std::uint64_t ok;
  asm volatile("mrs %0, s3_3_c2_c4_1\n\tcset %1, ne" : "=r"(v), "=r"(ok) : : "cc");
  return ok != 0;
}

} // namespace vtr::aarch64::cpu
