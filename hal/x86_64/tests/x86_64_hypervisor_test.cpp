// The search for a hypervisor's CPUID leaves, on a scripted CPUID, and the bounds on a
// published TSC frequency.
#include <cstdint>
#include <vtr/testing/testing.hpp>
#include <vtr/x86_64/cpu.hpp>
#include <vtr/x86_64/hypervisor.hpp>
#include <vtr/x86_64/tsc_math.hpp>

using namespace vtr;

namespace {

// Interfaces at up to two bases; every other leaf reads as zeros. Counts the reads.
struct scripted_cpuid {
  struct entry {
    std::uint32_t base = 0, highest = 0;
    x86_64::hypervisor_signature signature;
  };
  entry first, second;
  int* reads = nullptr;

  x86_64::cpu::cpuid_result operator()(std::uint32_t leaf) const noexcept {
    if (reads)
      ++*reads;
    for (const entry& e : {first, second})
      if (e.base != 0 && leaf == e.base)
        return {e.highest, e.signature.ebx, e.signature.ecx, e.signature.edx};
    return {};
  }
};

constexpr auto microsoft = x86_64::microsoft_signature;

} // namespace

TEST_CASE("KVM's leaves are found at the first base, where it puts them alone") {
  int reads = 0;
  const scripted_cpuid cpu{{0x40000000, 0x40000001, x86_64::kvm_signature}, {}, &reads};
  CHECK_EQ(x86_64::find_hypervisor_leaves(cpu, x86_64::kvm_signature), 0x40000000u);
  CHECK_EQ(reads, 1);
}

TEST_CASE("KVM's leaves are found behind Hyper-V's") {
  const scripted_cpuid cpu{{0x40000000, 0x4000000b, microsoft},
                           {0x40000100, 0x40000101, x86_64::kvm_signature}};
  CHECK_EQ(x86_64::find_hypervisor_leaves(cpu, x86_64::kvm_signature), 0x40000100u);
  CHECK_EQ(x86_64::find_hypervisor_leaves(cpu, microsoft), 0x40000000u);
}

TEST_CASE("a Hyper-V without KVM's leaves is asked twice, not 256 times") {
  int reads = 0;
  const scripted_cpuid cpu{{0x40000000, 0x4000000b, microsoft}, {}, &reads};
  CHECK_EQ(x86_64::find_hypervisor_leaves(cpu, x86_64::kvm_signature), 0u);
  CHECK_EQ(reads, 2);
}

TEST_CASE("another hypervisor's leaves in front do not shorten the search") {
  constexpr x86_64::hypervisor_signature xen{0x566e6558, 0x65584d4d, 0x4d4d566e};
  const scripted_cpuid cpu{{0x40000000, 0x40000005, xen},
                           {0x40000200, 0x40000201, x86_64::kvm_signature}};
  CHECK_EQ(x86_64::find_hypervisor_leaves(cpu, x86_64::kvm_signature), 0x40000200u);
}

TEST_CASE("the last base of the range is searched, and none past it") {
  const scripted_cpuid last{{0x4000ff00, 0x4000ff01, x86_64::kvm_signature}, {}};
  CHECK_EQ(x86_64::find_hypervisor_leaves(last, x86_64::kvm_signature), 0x4000ff00u);
  int reads = 0;
  const scripted_cpuid past{{0x40010000, 0x40010001, x86_64::kvm_signature}, {}, &reads};
  CHECK_EQ(x86_64::find_hypervisor_leaves(past, x86_64::kvm_signature), 0u);
  CHECK_EQ(reads, 256);
}

TEST_CASE("a signature that differs in one register is another interface") {
  auto s = x86_64::kvm_signature;
  s.ebx ^= 1;
  CHECK_EQ(x86_64::find_hypervisor_leaves(scripted_cpuid{{0x40000000, 0x40000001, s}, {}},
                                          x86_64::kvm_signature),
           0u);
  s = x86_64::kvm_signature;
  s.ecx ^= 1;
  CHECK_EQ(x86_64::find_hypervisor_leaves(scripted_cpuid{{0x40000000, 0x40000001, s}, {}},
                                          x86_64::kvm_signature),
           0u);
  s = x86_64::kvm_signature;
  s.edx ^= 1;
  CHECK_EQ(x86_64::find_hypervisor_leaves(scripted_cpuid{{0x40000000, 0x40000001, s}, {}},
                                          x86_64::kvm_signature),
           0u);
}

TEST_CASE("an interface with no leaf but its first is not used") {
  const scripted_cpuid cpu{{0x40000000, 0x40000000, x86_64::kvm_signature}, {}};
  CHECK_EQ(x86_64::find_hypervisor_leaves(cpu, x86_64::kvm_signature), 0u);
}

TEST_CASE("the APIC is reached through Hyper-V's MSRs where each leaf says so, and nowhere else") {
  // Bit 0 of the last two stands for what else they hold.
  struct leaves {
    std::uint32_t present = 1u << 31, highest = 0x4000000b, interface = 0x31237648;
    std::uint32_t privileges = 1u << 4 | 1, recommendations = 1u << 3 | 1;
    x86_64::cpu::cpuid_result operator()(std::uint32_t leaf) const noexcept {
      switch (leaf) {
      case 1:
        return {0, 0, present, 0};
      case 0x40000000:
        return {highest, 0, 0, 0};
      case 0x40000001:
        return {interface, 0, 0, 0};
      case 0x40000003:
        return {privileges, 0, 0, 0};
      case 0x40000004:
        return {recommendations, 0, 0, 0};
      default:
        return {};
      }
    }
  };
  CHECK(x86_64::hyperv_apic_msrs(leaves{}));
  leaves lacking{};
  lacking.present = 0;
  CHECK(!x86_64::hyperv_apic_msrs(lacking));
  lacking = {};
  lacking.highest = 0x40000003;
  CHECK(!x86_64::hyperv_apic_msrs(lacking));
  lacking.highest = 0x40000004;
  CHECK(x86_64::hyperv_apic_msrs(lacking));
  lacking.interface ^= 1;
  CHECK(!x86_64::hyperv_apic_msrs(lacking));
  lacking = {};
  lacking.privileges = 1;
  CHECK(!x86_64::hyperv_apic_msrs(lacking));
  lacking = {};
  lacking.recommendations = 1;
  CHECK(!x86_64::hyperv_apic_msrs(lacking));
}

TEST_CASE("a published TSC frequency outside 1 MHz to 100 GHz is refused") {
  CHECK_EQ(x86_64::plausible_tsc_hz(0), 0u);
  CHECK_EQ(x86_64::plausible_tsc_hz(999'999), 0u);
  CHECK_EQ(x86_64::plausible_tsc_hz(1'000'000), 1'000'000u);
  CHECK_EQ(x86_64::plausible_tsc_hz(3'400'000'000), 3'400'000'000u);
  CHECK_EQ(x86_64::plausible_tsc_hz(100'000'000'000), 100'000'000'000u);
  CHECK_EQ(x86_64::plausible_tsc_hz(100'000'000'001), 0u);
  CHECK_EQ(x86_64::plausible_tsc_hz(~std::uint64_t{0}), 0u);
}
