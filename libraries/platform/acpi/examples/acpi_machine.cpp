// Says what a PC is made of, from the tables that its firmware left in memory. The memory is
// a copy, saved from a running machine: each piece of it is an address and a file.
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <print>
#include <span>
#include <string>
#include <vector>
#include <vtr/acpi/acpi.hpp>

namespace acpi = vtr::acpi;

struct piece {
  std::uint64_t address;
  std::vector<char> bytes;
};
std::vector<piece> memory;

// Where the program finds `size` bytes of the machine's memory; nullptr if they were not saved.
const std::byte* look(std::uint64_t address, std::size_t size) noexcept {
  for (const piece& p : memory)
    if (address >= p.address && address - p.address <= p.bytes.size() &&
        size <= p.bytes.size() - (address - p.address))
      return std::as_bytes(std::span(p.bytes)).data() + (address - p.address);
  return nullptr;
}

int main(int argc, char** argv) {
  for (int i = 1; i + 1 < argc; i += 2) {
    std::ifstream file(argv[i + 1], std::ios::binary);
    memory.push_back(
        {std::stoull(argv[i], nullptr, 16), {std::istreambuf_iterator<char>(file), {}}});
  }

  acpi::tables pc;
  const auto found = pc.init(memory.empty() ? 0 : memory.front().address, look);
  if (!found) {
    std::println("{}", describe(found.error()));
    return 1;
  }

  const acpi::madt_info chips = pc.madt();
  std::println("{} processors", chips.processors);
  std::println("interrupts: local APIC at {:#x}, I/O APIC at {:#x}", chips.local_apic_address,
               chips.io_apic_address);

  const acpi::mcfg_window pci = pc.mcfg();
  std::println("PCI: buses {} to {}, their registers from {:#x}", pci.first_bus, pci.last_bus,
               pci.base);

  constexpr char names[][5] = {"HPET", "SRAT", "TPM2"};
  for (const auto& name : names)
    std::println("{}: {} bytes", name, pc.find(name).size());
}
