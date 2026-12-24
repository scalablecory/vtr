// The image code that usage guides show, booted: the examples themselves are linked into this
// image (CMakeLists.txt). acpi's acpi_image.cpp gets the pointer that the firmware left; the
// guide's other way, the search on a PC with a BIOS, is not taken here. cxxabi's
// cxxabi_image.cpp throws and catches. x86_64's x86_64_strobe.cpp needs nothing. xhci's
// xhci_pc.cpp finds the USB controller where the firmware has put it, and says what is plugged
// in.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/acpi/acpi.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/platform/platform.hpp>

// Mirrored from hal/xhci/examples/xhci_ports.hpp: change both.
struct plugged_in {
  unsigned port, usb_version;
  std::uint16_t vendor, product;
  std::string_view kind;
};

// The guides' functions.
bool find_tables(vtr::acpi::tables& pc, std::uint64_t rsdp);
void coffee_machine(void (&print)(const char*));
void strobe();
std::optional<vtr::pci::bar> find_usb(vtr::x86_64::pci_config_access config);
bool show_usb(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&));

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
  strobe();

  const auto usb = find_usb(pci_config());
  const auto at = usb ? pci_bridge().to_phys(usb->base, usb->size) : std::nullopt;
  if (!at || map_mmio(*at, usb->size) == nullptr) {
    print("guides: no USB controller\n");
    return 1;
  }
  const bool runs = show_usb(at->value, usb->size, [](const plugged_in& device) {
    print("guides: usb: port %u, USB %u: %04x:%04x, %s\n", device.port, device.usb_version,
          device.vendor, device.product, device.kind.data()); // a view of a literal
  });
  if (!runs) {
    print("guides: the USB controller has stopped\n");
    return 1;
  }
  print("guides demo ok\n");
  return 0;
}
