// Which processors to start, and what a record says that the library does not read; then the
// first question to a machine whose table of processors has one wrong bit.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <print>
#include <span>
#include <sstream>
#include <string>
#include <vector>
#include <vtr/acpi/acpi.hpp>

namespace acpi = vtr::acpi;

struct piece {
  std::uint64_t address;
  std::string bytes;
};
std::vector<piece> memory;

const std::byte* look(std::uint64_t address, std::size_t size) noexcept {
  for (const piece& p : memory)
    if (address >= p.address && address - p.address <= p.bytes.size() &&
        size <= p.bytes.size() - (address - p.address))
      return std::as_bytes(std::span(p.bytes)).data() + (address - p.address);
  return nullptr;
}

// guide: start
// Prints the processors to start, with room for `most`; `boot` is the one that runs already.
void plan(const acpi::tables& pc, std::uint32_t boot, std::size_t most) {
  std::array<std::uint32_t, 64> ids;
  const auto [listed, complete] = pc.list_processors(std::span(ids).first(most), boot);
  std::print("{} is up, start", listed[0]);
  for (const std::uint32_t id : listed.subspan(1))
    std::print(" {}", id);
  std::println("{}", complete ? "" : ", and there may be more");
}
// guide: end

// guide: entries
// Prints where a non-maskable interrupt reaches the processors (ACPI 6.5, 5.2.12.7).
void non_maskable(const acpi::tables& pc) {
  for (const acpi::entry record : acpi::entries(pc.find("APIC")))
    if (record.type == 4 && record.bytes.size() >= 6) {
      const auto processor = acpi::load<std::uint8_t>(&record.bytes[2]); // 255: each of them
      const auto input = acpi::load<std::uint8_t>(&record.bytes[5]);
      std::println("non-maskable: LINT{} of processor {}", input, processor);
    }
}
// guide: end

int main(int argc, char** argv) {
  if (argc < 3 || argc % 2 == 0) {
    std::println("usage: acpi_processors ADDRESS FILE [ADDRESS FILE]..., the root pointer first");
    return 1;
  }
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
    memory.push_back({address, bytes.str()});
  }
  acpi::tables pc;
  if (const auto ready = pc.init(memory.front().address, look); !ready) {
    std::println("{}", describe(ready.error()));
    return 1;
  }

  // guide: use
  plan(pc, 0, 64);
  plan(pc, 4, 3); // started by hand on another one, and with little room
  non_maskable(pc);
  // guide: end

  std::string& tables = memory.back().bytes;
  const std::size_t madt = tables.find("APIC");
  if (madt == std::string::npos || tables.size() - madt <= 60) {
    std::println("no table of processors in the last file");
    return 1;
  }
  // guide: damage
  tables[madt + 60] ^= 1; // one bit, in the table of processors
  std::println("one bit wrong: a table of {} bytes, {} processors in it", pc.find("APIC").size(),
               pc.madt().processors);
  plan(pc, 0, 64);
  // guide: end
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the answer cannot be written"), 1;
}
