// Fuzzes table discovery over a physical memory image the input supplies: the RSDP at
// address 16, and every pointer and length in it, the root table and the tables it lists
// taken as found. Checks that init, find and the MADT walk stay in bounds and terminate.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vtr/acpi/acpi.hpp>

namespace {
std::byte memory[16384];
std::size_t memory_size = 0;
const std::byte* translate(std::uint64_t phys, std::size_t len) noexcept {
  return phys <= memory_size && len <= memory_size - phys ? memory + phys : nullptr;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  memory_size = std::min(size, sizeof memory);
  std::memcpy(memory, data, memory_size);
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
  return 0;
}
