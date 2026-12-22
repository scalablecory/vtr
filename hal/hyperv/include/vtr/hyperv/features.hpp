// Whether this guest runs on Hyper-V (or on a hypervisor with its interface: QEMU/KVM's
// hv-* properties), and what the partition may use. From the Hypervisor Top-Level Functional
// Specification (TLFS), "Feature and Interface Discovery" and HV_PARTITION_PRIVILEGE_MASK.
//
// The interface signature "Hv#1" decides, never the vendor string. Each part of this
// component takes the `features` found here and refuses to start without the privileges it
// needs, naming the one missing: touching a register the partition may not is a #GP, which
// says nothing of the cause.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/hyperv/error.hpp>
#include <vtr/x86_64/cpu.hpp>
#include <vtr/x86_64/hypervisor.hpp>

namespace vtr::hyperv {

// The privileges used here, as bits of the mask CPUID leaf 0x40000003 gives in EAX (low
// half) and EBX.
enum class privilege : std::uint64_t {
  reference_counter = 1ull << 1,
  synic = 1ull << 2,
  synthetic_timers = 1ull << 3,
  hypercalls = 1ull << 5,
  vp_index = 1ull << 6,
  reference_tsc = 1ull << 9,
  post_messages = 1ull << 36,
  signal_events = 1ull << 37,
};

// The error that names a missing privilege.
constexpr error missing(privilege needed) noexcept {
  switch (needed) {
  case privilege::reference_counter:
    return error::no_reference_counter;
  case privilege::synic:
    return error::no_synic;
  case privilege::synthetic_timers:
    return error::no_synthetic_timers;
  case privilege::hypercalls:
    return error::no_hypercalls;
  case privilege::vp_index:
    return error::no_vp_index;
  case privilege::reference_tsc:
    return error::no_reference_tsc;
  case privilege::post_messages:
    return error::no_post_messages;
  case privilege::signal_events:
    return error::no_signal_events;
  }
  return error::not_hyperv;
}

// What the hypervisor offers this partition. Only discover makes one that holds anything.
struct features {
  std::uint64_t privileges = 0; // bits of `privilege`, and others
  bool direct_timers = false;   // a synthetic timer can assert an interrupt vector itself

  [[nodiscard]] constexpr bool has(privilege wanted) const noexcept {
    return (privileges & static_cast<std::uint64_t>(wanted)) != 0;
  }
  // Throws: `invalid_argument` (`unsupported`, with the `error` that names it) for the first
  // of `needed` this partition does not have.
  template <class... Privilege>
  constexpr void require(Privilege... needed) const {
    (void)((has(needed) || (raise<invalid_argument>(missing(needed)), false)) && ...);
  }
};

// Reads the leaves through `cpuid(leaf)` (cpu::cpuid, or a test's script). Empty when no
// hypervisor is present, or its interface is not Hyper-V's.
template <class Cpuid>
[[nodiscard]] constexpr std::optional<features> discover(Cpuid cpuid) noexcept {
  constexpr std::uint32_t hypervisor_present = 1u << 31; // CPUID leaf 1, ECX
  constexpr std::uint32_t lowest_highest_leaf = 0x40000005;
  constexpr std::uint32_t direct_timers = 1u << 19; // the features leaf, EDX
  if (!(cpuid(1).ecx & hypervisor_present) ||
      cpuid(x86_64::hypervisor_leaves_begin).eax < lowest_highest_leaf ||
      cpuid(x86_64::hyperv_interface_leaf).eax != x86_64::hyperv_interface)
    return std::nullopt;
  const auto leaf = cpuid(x86_64::hyperv_features_leaf);
  return features{std::uint64_t{leaf.ebx} << 32 | leaf.eax, (leaf.edx & direct_timers) != 0};
}
[[nodiscard]] inline std::optional<features> discover() noexcept {
  return discover([](std::uint32_t leaf) { return x86_64::cpu::cpuid(leaf); });
}

// discover, for a guest that cannot run elsewhere.
// Throws: `invalid_argument` (`unsupported`, `error::not_hyperv`) when it finds nothing.
[[nodiscard]] inline features require_hyperv() {
  const auto found = discover();
  if (!found)
    raise<invalid_argument>(error::not_hyperv);
  return *found;
}

} // namespace vtr::hyperv
