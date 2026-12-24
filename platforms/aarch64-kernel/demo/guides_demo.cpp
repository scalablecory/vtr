// The board code that the usage guides show, booted: the example files themselves are linked
// into this image (CMakeLists.txt), and here they get what start-up code would give them.
// On QEMU's virt: libraries/platform/devicetree's devicetree_image.cpp with the tree that
// QEMU passed, libraries/platform/pci's pci_image.cpp with the tree's ECAM window,
// libraries/platform/regs' regs_board.cpp with the machine's PL011, which has its data and
// flag registers where the RP2350's UART has them, hal/arm's arm_scanner_virt.cpp with the
// barcodes that the test types, and last hal/aarch64's aarch64_greenhouse.cpp without a
// thermometer: its null pointer ends the program.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/platform/platform.hpp>

// The guides' functions.
std::optional<vtr::devicetree::blob> tree_at(const std::byte* address);
std::optional<vtr::devicetree::reg_entry> first_memory(const vtr::devicetree::blob& tree);
std::optional<vtr::pci::address> find_network_card(volatile std::uint32_t* window, unsigned buses);
bool hello_at(std::uintptr_t address);
struct thermometer;
void greenhouse(const thermometer* sensor);
int till_on_virt(int wanted, void (*sell)(std::string_view code));

namespace {

std::array<std::array<char, 14>, 2> codes{}; // what the till sold, each with a zero behind it
std::size_t sold_codes = 0;

void sold(std::string_view code) { code.copy(codes[sold_codes++].data(), code.size()); }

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
  // The console is this port too: nothing is printed until the till is closed.
  print("guides: arm: scan now\n");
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
