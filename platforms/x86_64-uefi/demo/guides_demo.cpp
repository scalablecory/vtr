// The board code that the usage guide of libraries/platform/acpi shows, booted: its example
// acpi_image.cpp itself is linked into this image (CMakeLists.txt) and gets the pointer that
// the firmware left. The guide's other way, the search on a PC with a BIOS, is not taken here.
#include <cstdint>
#include <vtr/acpi/acpi.hpp>
#include <vtr/platform/platform.hpp>

// The guide's function.
bool find_tables(vtr::acpi::tables& pc, std::uint64_t rsdp);

int vtr::platform::app_main() noexcept {
  acpi::tables pc;
  if (info().rsdp == 0 || !find_tables(pc, info().rsdp)) {
    print("guides: no ACPI tables\n");
    return 1;
  }
  print("guides: acpi: %u processors\n", static_cast<unsigned>(pc.madt().processors));
  print("guides demo ok\n");
  return 0;
}
