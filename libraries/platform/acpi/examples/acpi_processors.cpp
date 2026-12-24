// Which processors to start, and which memory is near each of them; then the same question to
// a machine whose table of processors has one wrong bit.
#include <algorithm>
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
  const unsigned count = pc.processor_ids(std::span(ids).first(most), boot);
  std::print("room for {:2}: {} is up, start", most, ids[0]);
  for (const auto id : std::span(ids).first(count).subspan(1))
    std::print(" {}", id);
  std::println("");
}
// guide: end

// guide: entries
// Calls f with each entry of a table. An entry begins with its type and its length.
void each_entry(std::span<const std::byte> table, std::size_t at, auto f) {
  while (at + 2 <= table.size()) {
    const auto length = std::to_integer<std::size_t>(table[at + 1]);
    if (length < 2 || length > table.size() - at)
      return; // damaged: what follows cannot be found
    f(std::to_integer<int>(table[at]), table.subspan(at, length));
    at += length;
  }
}

// Prints the memory and the running processors of each node, from the SRAT (ACPI 6.5, 5.2.16).
void nodes(const acpi::tables& pc) {
  const auto srat = pc.find("SRAT");
  each_entry(srat, 48, [&](int type, std::span<const std::byte> bank) {
    if (type != 1 || bank.size() < 40 || !(acpi::load<std::uint32_t>(bank.data() + 28) & 1))
      return; // not memory, or not in use
    const auto node = acpi::load<std::uint32_t>(bank.data() + 2);
    const auto base = acpi::load<std::uint64_t>(bank.data() + 8);
    const auto size = acpi::load<std::uint64_t>(bank.data() + 16);
    std::print("node {}: {:6} KiB at {:#9x}, processors", node, size >> 10, base);

    pc.for_each_processor([&](std::uint32_t id) {
      each_entry(srat, 48, [&](int kind, std::span<const std::byte> cpu) {
        if (kind != 0 || cpu.size() < 16 || !(acpi::load<std::uint32_t>(cpu.data() + 4) & 1))
          return; // not a processor with a small id, or not in use
        const auto high = acpi::load<std::uint32_t>(cpu.data() + 8) & 0xffff'ff00; // its node
        if (std::to_integer<std::uint32_t>(cpu[3]) == id &&
            (high | std::to_integer<std::uint32_t>(cpu[2])) == node)
          std::print(" {}", id);
      });
      return true; // go on to the next processor
    });
    std::println("");
  });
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
  nodes(pc);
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
