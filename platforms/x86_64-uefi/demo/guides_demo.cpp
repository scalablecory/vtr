// The image code that usage guides show, booted: the examples themselves are linked into this
// image (CMakeLists.txt). acpi's acpi_image.cpp gets the pointer that the firmware left; the
// guide's other way, the search on a PC with a BIOS, is not taken here. cxxabi's
// cxxabi_image.cpp throws and catches.
#include <cstdint>
#include <vtr/acpi/acpi.hpp>
#include <vtr/platform/platform.hpp>

// The guides' functions.
bool find_tables(vtr::acpi::tables& pc, std::uint64_t rsdp);
void coffee_machine(void (&print)(const char*));

namespace {
void print_line(const char* text) { vtr::platform::print("%s\n", text); }
} // namespace

int vtr::platform::app_main() noexcept {
  acpi::tables pc;
  if (info().rsdp == 0 || !find_tables(pc, info().rsdp)) {
    print("guides: no ACPI tables\n");
    return 1;
  }
  print("guides: acpi: %u processors\n", static_cast<unsigned>(pc.madt().processors));
  coffee_machine(print_line);
  print("guides demo ok\n");
  return 0;
}
