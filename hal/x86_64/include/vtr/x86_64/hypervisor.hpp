// Finding a hypervisor's CPUID leaves. A hypervisor answers leaves from 0x40000000 on:
// the first gives its highest leaf in EAX and its signature in EBX, ECX and EDX. One that
// presents several interfaces puts each at the next multiple of 0x100: QEMU moves KVM's
// leaves to 0x40000100 as soon as one Hyper-V property is on, since Hyper-V's own must be
// at 0x40000000. So an interface is searched for by its signature, over the range Linux
// searches (0x40000000 to 0x4000ff00).
//
// Separate from machine.cpp so that the search is tested on the host with a scripted CPUID
// (tests/hypervisor_test.cpp).
#pragma once

#include <cstdint>

namespace vtr::x86_64 {

// EBX, ECX and EDX of an interface's first leaf.
struct hypervisor_signature {
  std::uint32_t ebx = 0, ecx = 0, edx = 0;
};
inline constexpr hypervisor_signature kvm_signature{0x4b4d564b, 0x564b4d56, 0x4d}; // KVMKVMKVM
inline constexpr hypervisor_signature microsoft_signature{0x7263694d, 0x666f736f,
                                                          0x76482074}; // Microsoft Hv

inline constexpr std::uint32_t hypervisor_leaves_begin = 0x40000000;
inline constexpr std::uint32_t hypervisor_leaves_end = 0x40010000;

// The first leaf of the interface with this signature, or 0 if no hypervisor presents it or
// it has no leaf but its first. `cpuid(leaf)` returns the four registers (cpu::cpuid).
//
// Each leaf read is a VM exit, and a search that finds nothing reads all 256 bases. Behind
// Hyper-V's own leaves only the next base is read: QEMU puts KVM's there and nowhere else
// (KVM_CPUID_SIGNATURE_NEXT), and a real Hyper-V presents no second interface.
template <class Cpuid>
[[nodiscard]] constexpr std::uint32_t find_hypervisor_leaves(Cpuid cpuid,
                                                             hypervisor_signature wanted) noexcept {
  std::uint32_t end = hypervisor_leaves_end;
  for (std::uint32_t base = hypervisor_leaves_begin; base < end; base += 0x100) {
    const auto first = cpuid(base);
    if (first.ebx == wanted.ebx && first.ecx == wanted.ecx && first.edx == wanted.edx)
      return first.eax > base ? base : 0;
    if (base == hypervisor_leaves_begin && first.ebx == microsoft_signature.ebx &&
        first.ecx == microsoft_signature.ecx && first.edx == microsoft_signature.edx)
      end = hypervisor_leaves_begin + 0x200;
  }
  return 0;
}

// Hyper-V's interface, which is always at 0x40000000 (TLFS, "Feature and Interface
// Discovery"): leaf 0x40000001 gives the interface signature, which decides compatibility
// (the vendor string in the first leaf does not), and 0x40000003 the partition's privileges.
inline constexpr std::uint32_t hyperv_interface_leaf = 0x40000001;
inline constexpr std::uint32_t hyperv_interface = 0x31237648; // "Hv#1"
inline constexpr std::uint32_t hyperv_features_leaf = 0x40000003;
// AccessFrequencyRegs, in EAX of the features leaf: the partition may read the register below.
inline constexpr std::uint32_t hyperv_access_frequencies = 1u << 11;
inline constexpr std::uint32_t hyperv_tsc_frequency_msr = 0x40000022; // in Hz

// Whether to reach the end-of-interrupt and interrupt command registers of an APIC without the
// x2APIC through Hyper-V's two MSRs (TLFS, "Local APIC MSR Accesses"; xapic.hpp has their
// numbers): the partition may (AccessIntrCtrlRegs) and the hypervisor recommends it, as it does
// where each access of the memory-mapped registers leaves the guest to be emulated.
template <class Cpuid>
[[nodiscard]] constexpr bool hyperv_apic_msrs(Cpuid cpuid) noexcept {
  constexpr std::uint32_t hypervisor_present = 1u << 31; // CPUID leaf 1, ECX
  constexpr std::uint32_t recommendations_leaf = 0x40000004;
  constexpr std::uint32_t may_access = 1u << 4, recommended = 1u << 3; // EAX of each leaf
  return (cpuid(1).ecx & hypervisor_present) != 0 &&
         cpuid(hypervisor_leaves_begin).eax >= recommendations_leaf &&
         cpuid(hyperv_interface_leaf).eax == hyperv_interface &&
         (cpuid(hyperv_features_leaf).eax & may_access) != 0 &&
         (cpuid(recommendations_leaf).eax & recommended) != 0;
}

} // namespace vtr::x86_64
