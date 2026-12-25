// The image code that usage guides show, booted: the examples themselves are linked into this
// image (CMakeLists.txt). acpi's acpi_image.cpp gets the pointer that the firmware left; the
// guide's other way, the search on a PC with a BIOS, is not taken here. cxxabi's
// cxxabi_image.cpp throws and catches. x86_64's x86_64_strobe.cpp needs nothing. xhci's
// xhci_pc.cpp starts the USB controller and says what is plugged in.
#include <cstdint>
#include <string_view>
#include <vtr/acpi/acpi.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/platform/pci_devices.hpp>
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
bool show_usb(vtr::platform::pci_machine& pc, vtr::exec::executor& time,
              vtr::platform::idle_source& idle, vtr::exec::interrupt_source& interrupts,
              vtr::machine::msi_message line, void (*show)(const plugged_in&));

namespace {

void print_line(const char* text) { vtr::platform::print("%s\n", text); }

void print_device(const plugged_in& device) {
  vtr::platform::print("guides: usb: port %u, USB %u: %04x:%04x, %s\n", device.port,
                       device.usb_version, device.vendor, device.product,
                       device.kind.data()); // a view of a literal
}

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

  tsc_clock clock;
  exec::executor time{time::clock_ref(clock)};
  exec::interrupt_source interrupts(time);
  interrupt_lines lines;
  lines.set_sink(&interrupts);
  idle_source idle;
  pci_machine machine = pci_devices();
  try {
    if (!show_usb(machine, time, idle, interrupts, lines.message_for(0), &print_device)) {
      print("guides: the USB controller has stopped\n");
      return 1;
    }
  } catch (const failure& e) {
    print("guides: %s\n", e.what());
    return 1;
  }
  // It slept until the controller called: the timer ran for the waits of the program.
  const interrupt_counts woken = interrupts_taken();
  print("guides: usb: woken %u times by the controller and %u by the timer\n",
        static_cast<unsigned>(woken.device), static_cast<unsigned>(woken.timer));
  if (woken.device == 0)
    return 1;
  print("guides demo ok\n");
  return 0;
}
