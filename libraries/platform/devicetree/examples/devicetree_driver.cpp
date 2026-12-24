// What a serial port driver needs to start, on whatever board it finds itself: registers,
// interrupt, clock, and the addresses that a DMA engine beside it uses for memory. Takes .dtb
// files.
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <print>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

std::string_view text(const dt::node& node, std::string_view name) {
  const auto property = node.find(name);
  return property ? property->string().value_or("?") : "?";
}

// guide: driver
struct uart {
  dt::node node;
  std::uint64_t registers;       // where the CPU finds them
  dt::blob::specifier interrupt; // the controller, and its own numbers for the line
  std::uint64_t clock_hz;
};

// The first PL011 of the board that is in use and says all that the driver needs.
std::optional<uart> find_uart(const dt::blob& tree) {
  std::optional<uart> found;
  tree.each_compatible("arm,pl011", [&](const dt::node& node) {
    const auto status = text(node, "status");
    if (status != "?" && status != "okay" && status != "ok")
      return true; // disabled, or kept for somebody else: look at the next one
    const auto registers = tree.cpu_reg(node, 0);
    const auto interrupt = tree.interrupt(node, 0);
    const auto clock = tree.clock_rate(node, 0);
    if (registers && interrupt && clock)
      found = uart{node, registers->address, *interrupt, *clock};
    return !found;
  });
  return found;
}
// guide: end

// guide: show
void show(const dt::blob& tree) {
  std::println("{}", text(tree.root(), "model"));
  const auto port = find_uart(tree);
  if (!port) {
    std::println("  no PL011 here");
    return;
  }
  std::println("  registers at {:#x} (its bus says {:#x})", port->registers,
               port->node.reg(0)->address);

  std::print("  interrupt");
  for (const auto cell : std::span(port->interrupt.cells).first(port->interrupt.count))
    std::print(" {}", cell);
  std::println(" of {}", text(port->interrupt.provider, "compatible"));

  std::println("  clock {} Hz", port->clock_hz);

  for (const std::uint64_t buffer : {0x0010'0000, 0x5000'0000})
    if (const auto bus = tree.dma_address(port->node, buffer))
      std::println("  memory at {:#x}: DMA uses {:#x}", buffer, *bus);
    else
      std::println("  memory at {:#x}: out of reach for DMA", buffer);
}
// guide: end

int main(int argc, char** argv) {
  for (const char* name : std::span(argv, argv + argc).subspan(1)) {
    std::ifstream file(name, std::ios::binary);
    const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
    const auto tree = dt::blob::parse(std::as_bytes(std::span(bytes)));
    if (!tree)
      return 1;
    show(*tree);
  }
}
