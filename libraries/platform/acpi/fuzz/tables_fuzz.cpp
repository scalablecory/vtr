// Fuzzes table discovery over a physical memory image the input supplies: the RSDP at
// address 16, and every pointer and length in it, the root table and the tables it lists
// taken as found. Checks that init, find and every walk stay in bounds and terminate, and that
// two questions with one answer agree.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/acpi/acpi.hpp>

namespace {
std::byte memory[16384];
std::size_t memory_size = 0;
const std::byte* translate(std::uint64_t phys, std::size_t len) noexcept {
  return phys <= memory_size && len <= memory_size - phys ? memory + phys : nullptr;
}
void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

// Everything that goes through the tables: each answer lies in the image and is one that the
// contract allows, and there are no more answers than the image has room for.
void ask(const vtr::acpi::tables& t) {
  std::size_t steps = 0;
  const auto in_bounds = [&](std::span<const std::byte> bytes) {
    require(bytes.data() >= memory && bytes.data() + bytes.size() <= memory + memory_size);
    require(++steps <= 8 * sizeof memory);
  };
  for (const vtr::acpi::table table : t) {
    in_bounds(table.bytes());
    require(table.name().size() == 4 && table.bytes().size() >= 36);
  }
  steps = 0;
  for (const auto table : {t.find("APIC"), t.find("SRAT")})
    for (const vtr::acpi::entry record : vtr::acpi::entries(table)) {
      in_bounds(record.bytes);
      require(record.bytes.size() >= 2);
    }
  for (const vtr::acpi::memory_piece piece : t.memory_nodes())
    require(piece.size != 0 && piece.address + (piece.size - 1) >= piece.address);
  for ([[maybe_unused]] const vtr::acpi::processor cpu : t.processor_nodes())
    require(++steps <= 8 * sizeof memory);
  for (unsigned irq = 0; irq < 17; ++irq)
    if (const auto input = t.interrupt_input(irq))
      require(irq < 16 && input->io_apic != 0 && input->pin < 240);

  std::uint32_t listed[8], same[8];
  const auto found = t.list_processors(listed, 1);
  require(found.listed.size() == t.processor_ids(same, 1) &&
          std::equal(found.listed.begin(), found.listed.end(), same));
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  memory_size = std::min(size, sizeof memory);
  std::memcpy(memory, data, memory_size);
  // What the search finds, `init` takes, but for the list behind it.
  if (const auto root = vtr::acpi::search({memory, memory_size}, 0)) {
    vtr::acpi::tables found;
    const auto ready = found.init(*root, &translate);
    require(*root % 16 == 0 && (ready || ready.error() == vtr::acpi::error::bad_table_list ||
                                *root + 36 > memory_size));
  }
  vtr::acpi::tables t;
  if (!t.init(16, &translate))
    return 0;
  for (unsigned i = 0; i < 4; ++i)
    (void)t.find("SSDT", i);
  (void)t.find("FACP");
  const auto m = t.madt();
  if (m.processors > memory_size) // each counted processor is an entry in the image
    __builtin_trap();
  for (std::uint16_t seg : {std::uint16_t{0}, std::uint16_t{1}})
    if (const auto w = t.mcfg(seg); w.base != 0 && (w.last_bus < w.first_bus || (w.base & 0xfffff)))
      __builtin_trap();
  ask(t);
  return 0;
}
