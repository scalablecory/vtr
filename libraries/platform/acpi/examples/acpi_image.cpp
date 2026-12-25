// The tables in an image without an operating system, found by the address that UEFI gives or,
// on a PC with a BIOS, by a search.
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/acpi/acpi.hpp>

// guide: image
namespace acpi = vtr::acpi;

// This image has the first 4 GiB mapped, each address at itself.
const std::byte* mapped(std::uint64_t address, std::size_t size) noexcept {
  constexpr std::uint64_t end = std::uint64_t{4} << 30;
  return address < end && size <= end - address ? acpi::identity(address, size) : nullptr;
}

// `rsdp` is the pointer from UEFI's configuration table, or 0 on a machine without UEFI.
bool find_tables(acpi::tables& pc, std::uint64_t rsdp) {
  if (rsdp == 0) { // look where a BIOS leaves it
    const std::span bios(mapped(0xe'0000, 0x2'0000), 0x2'0000);
    rsdp = acpi::search(bios, 0xe'0000).value_or(0);
  }
  return pc.init(rsdp, mapped).has_value(); // `describe(error)` says what is wrong
}
// guide: end

// Something for the linker to keep, as the image's start-up code would call it.
bool boot(std::uint64_t rsdp) {
  acpi::tables pc;
  return find_tables(pc, rsdp) && pc.madt().processors != 0;
}
