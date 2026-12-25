// Which processors to start, and what a record says that the library does not read; then the
// first question to a machine whose table of processors has one wrong bit.
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/acpi/acpi.hpp>

namespace acpi = vtr::acpi;

struct piece {
  std::uint64_t address;
  std::vector<char> bytes;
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
  for (int i = 1; i + 1 < argc; i += 2) {
    std::ifstream file(argv[i + 1], std::ios::binary);
    memory.push_back(
        {std::stoull(argv[i], nullptr, 16), {std::istreambuf_iterator<char>(file), {}}});
  }
  acpi::tables pc;
  if (memory.empty() || !pc.init(memory.front().address, look))
    return 1;

  // guide: use
  plan(pc, 0, 64);
  plan(pc, 4, 3); // started by hand on another one, and with little room
  non_maskable(pc);
  // guide: end

  std::vector<char>& tables = memory.back().bytes;
  const std::size_t madt = std::string_view(tables.data(), tables.size()).find("APIC");
  // guide: damage
  tables[madt + 60] ^= 1; // one bit, in the table of processors
  std::println("one bit wrong: a table of {} bytes, {} processors in it", pc.find("APIC").size(),
               pc.madt().processors);
  plan(pc, 0, 64);
  // guide: end
}
