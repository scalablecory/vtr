// acpi: finding firmware tables from the RSDP and reading the MADT (processors, local and
// I/O APIC addresses). On bare metal the RSDP address comes from UEFI and physical
// addresses are identity-mapped; here a buffer stands in for physical memory.
#include <cstdio>
#include <cstring>
#include <vtr/acpi/acpi.hpp>

namespace {
alignas(8) std::byte phys[1024];
const std::byte* translate(std::uint64_t p, std::size_t len) noexcept {
  return p + len <= sizeof phys ? phys + p : nullptr;
}
template <class T>
void put(std::size_t at, T v) {
  std::memcpy(phys + at, &v, sizeof v);
}
void seal(std::size_t at, std::size_t len, std::size_t field) { // make the bytes sum to zero
  phys[at + field] = std::byte{0};
  std::uint8_t s = 0;
  for (std::size_t i = 0; i < len; ++i)
    s = static_cast<std::uint8_t>(s + std::to_integer<std::uint8_t>(phys[at + i]));
  phys[at + field] = std::byte(static_cast<std::uint8_t>(-s));
}
} // namespace

int main() {
  // RSDP (revision 2) at 0x10 -> XSDT at 0x100 -> MADT ("APIC") at 0x200.
  std::memcpy(phys + 0x10, "RSD PTR ", 8);
  put<std::uint8_t>(0x10 + 15, 2);
  put<std::uint32_t>(0x10 + 20, 36);
  put<std::uint64_t>(0x10 + 24, 0x100);
  seal(0x10, 20, 8);
  seal(0x10, 36, 32);
  std::memcpy(phys + 0x100, "XSDT", 4);
  put<std::uint32_t>(0x100 + 4, 44);
  put<std::uint64_t>(0x100 + 36, 0x200);
  seal(0x100, 44, 9);
  const std::uint32_t madt_len = 44 + 8 * 2;
  std::memcpy(phys + 0x200, "APIC", 4);
  put<std::uint32_t>(0x200 + 4, madt_len);
  put<std::uint32_t>(0x200 + 36, 0xfee00000); // local APIC
  for (std::size_t e = 0x200 + 44; e < 0x200 + madt_len; e += 8) {
    put<std::uint8_t>(e, 0); // processor local APIC
    put<std::uint8_t>(e + 1, 8);
    put<std::uint32_t>(e + 4, 1); // enabled
  }
  seal(0x200, madt_len, 9);

  vtr::acpi::tables t;
  if (!t.init(0x10, &translate))
    return 1;
  const auto m = t.madt();
  std::printf("ACPI revision %u: %u processors, local APIC at %08x\n", t.revision(), m.processors,
              m.local_apic_address);
  return m.processors == 2 ? 0 : 1;
}
