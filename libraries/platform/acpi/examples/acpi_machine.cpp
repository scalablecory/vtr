// Says what a PC is made of, from the tables that its firmware left in memory. The memory is
// a copy, saved from a running machine: each piece of it is an address and a file.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <print>
#include <span>
#include <sstream>
#include <string>
#include <vtr/acpi/acpi.hpp>

namespace acpi = vtr::acpi;

int main(int argc, char** argv) {
  if (argc < 3 || argc % 2 == 0) {
    std::println("usage: acpi_machine ADDRESS FILE [ADDRESS FILE]...");
    return 1;
  }
  std::map<std::uint64_t, std::string> memory;
  for (int i = 1; i < argc; i += 2) {
    char* end = argv[i];
    const std::uint64_t address = std::strtoull(argv[i], &end, 16);
    if (end == argv[i] || *end != '\0') {
      std::println("{}: not an address, such as f5290", argv[i]);
      return 1;
    }
    std::ostringstream bytes;
    if (!(bytes << std::ifstream(argv[i + 1], std::ios::binary).rdbuf())) {
      std::println("{}: cannot be read, or is empty", argv[i + 1]);
      return 1;
    }
    memory[address] = bytes.str();
  }

  // Where the program finds `size` bytes of the machine's memory; null if they were not saved.
  acpi::basic_tables pc([&](std::uint64_t address, std::size_t size) -> const std::byte* {
    auto piece = memory.upper_bound(address);
    if (piece == memory.begin())
      return nullptr;
    --piece;
    const auto bytes = std::as_bytes(std::span(piece->second));
    const std::uint64_t at = address - piece->first;
    return at <= bytes.size() && size <= bytes.size() - at ? bytes.data() + at : nullptr;
  });

  // A BIOS leaves the root pointer below 1 MiB; UEFI says where it is.
  std::uint64_t root = 0;
  for (const auto& [address, bytes] : memory)
    if (const auto found = acpi::search(std::as_bytes(std::span(bytes)), address))
      root = *found;
  if (const auto ready = pc.init(root); !ready) {
    std::println("{}", describe(ready.error()));
    return 1;
  }

  for (const acpi::table table : pc)
    std::println("{}: {} bytes", table.name(), table.bytes().size());

  for (const acpi::memory_piece piece : pc.memory_nodes()) {
    std::print("node {}: {} KiB at {:#x}, processors", piece.node, piece.size >> 10, piece.address);
    for (const acpi::processor cpu : pc.processor_nodes())
      if (cpu.node == piece.node)
        std::print(" {}", cpu.id);
    std::println("");
  }

  if (const auto input = pc.interrupt_input(4))
    std::println("the first serial port: input {} of the I/O APIC at {:#x}, {}", input->pin,
                 input->io_apic, input->level ? "level" : "edge");
  if (const acpi::mcfg_window pci = pc.mcfg(); pci.base != 0)
    std::println("PCI: buses {} to {}, their registers from {:#x}", pci.first_bus, pci.last_bus,
                 pci.base);
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the answer cannot be written"), 1;
}
