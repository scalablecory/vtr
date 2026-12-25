// The board code that the usage guides show, booted: the example files themselves are linked
// into this image (CMakeLists.txt), and here they get what start-up code would give them.
// On QEMU's virt: libraries/platform/devicetree's devicetree_image.cpp with the tree that
// QEMU passed, libraries/platform/pci's pci_image.cpp with the tree's ECAM window,
// libraries/platform/regs' regs_board.cpp with the machine's PL011, which has its data and
// flag registers where the RP2350's UART has them, hal/xhci's xhci_board.cpp with qemu-xhci on
// the PCIe host, hal/arm's arm_scanner_virt.cpp with the barcodes that the test types, and
// last hal/aarch64's aarch64_greenhouse.cpp without a thermometer: its null pointer ends the
// program.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/platform/pci_devices.hpp>
#include <vtr/platform/platform.hpp>

// The guides' functions.
std::optional<vtr::devicetree::blob> tree_at(const std::byte* address);
std::optional<vtr::devicetree::reg_entry> first_memory(const vtr::devicetree::blob& tree);
std::optional<vtr::pci::address> find_network_card(volatile std::uint32_t* window, unsigned buses);
bool hello_at(std::uintptr_t address);
void give_addresses(vtr::pci::ecam_access config, const vtr::pci::resources& free);
struct plugged_in { // mirrored in hal/xhci/examples/xhci_ports.hpp: change both
  unsigned port, usb_version;
  std::uint16_t vendor, product;
  std::string_view kind;
};
bool show_usb(vtr::platform::pci_machine& pc, vtr::exec::executor& time,
              vtr::platform::idle_source& idle, void (*show)(const plugged_in&));
struct thermometer;
void greenhouse(const thermometer* sensor);
int till_on_virt(int wanted, void (*sell)(std::string_view code));

namespace {

std::array<std::array<char, 14>, 2> codes{}; // what the till sold, each with a zero behind it
std::size_t sold_codes = 0;

void sold(std::string_view code) { code.copy(codes[sold_codes++].data(), code.size()); }

void print_device(const plugged_in& device) {
  vtr::platform::print("guides: usb: port %u, USB %u: %04x:%04x, %s\n", device.port,
                       device.usb_version, device.vendor, device.product,
                       device.kind.data()); // a view of a literal
}

} // namespace

int vtr::platform::app_main() noexcept {
  using ull = unsigned long long;

  const auto found = tree_at(reinterpret_cast<const std::byte*>(info().dtb));
  const auto bank = found ? first_memory(*found) : std::nullopt;
  if (!bank) {
    print("guides: no memory in the tree\n");
    return 1;
  }
  print("guides: devicetree: memory at 0x%llx, %llu MiB\n", static_cast<ull>(bank->address),
        static_cast<ull>(bank->size >> 20));
  if (tree_at(nullptr)) {
    print("guides: a tree at no address\n");
    return 1;
  }

  (void)pci_config(); // maps the window as device memory
  if (!pci_host()) {
    print("guides: no PCIe host bridge in the tree\n");
    return 1;
  }
  const auto card = find_network_card(reinterpret_cast<volatile std::uint32_t*>(pci_host()->ecam),
                                      pci_host()->last_bus + 1u);
  if (!card) {
    print("guides: no network card\n");
    return 1;
  }
  print("guides: pci: a network card at %02x:%02x.%x\n", card->bus, card->device, card->function);

  bool sent = false;
  found->each_compatible("arm,pl011", [&](const devicetree::node& uart) {
    const auto registers = found->cpu_reg(uart, 0);
    sent = registers && hello_at(registers->address);
    return false; // the first is enough
  });
  if (!sent) {
    print("guides: the UART does not take the text\n");
    return 1;
  }

  give_addresses(pci_config(), pci_resources());
  try {
    counter_clock clock;
    exec::executor time{time::clock_ref(clock)};
    idle_source idle;
    pci_machine machine = pci_devices();
    if (!show_usb(machine, time, idle, &print_device)) {
      print("guides: the USB controller has stopped\n");
      return 1;
    }
  } catch (const failure& e) {
    print("guides: %s\n", e.what());
    return 1;
  }

  // The console is the scanner's port too: nothing is printed until the till is closed. The till
  // says when to scan.
  const int taken = till_on_virt(2, sold);
  if (taken != 2) {
    print("guides: arm: %d codes\n", taken);
    return 1;
  }
  for (const auto& code : codes)
    print("guides: arm: sold %s\n", code.data());

  print("guides demo ok\n");
  greenhouse(nullptr);
  print("guides: a thermometer at no address\n");
  return 0;
}
