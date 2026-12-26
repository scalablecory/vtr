// What a serial port driver needs to start, on whatever board it finds itself: registers,
// interrupt, clock, and the addresses that a DMA engine beside it uses for memory. Takes .dtb
// files.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <optional>
#include <print>
#include <span>
#include <sstream>
#include <string>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

// guide: driver
struct uart {
  dt::node node;
  std::uint64_t registers;       // where the CPU finds them
  dt::blob::specifier interrupt; // the controller, and its own numbers for the line
  std::uint64_t clock_hz;
};

// The first PL011 of the board that says all that the driver needs.
std::optional<uart> find_uart(const dt::blob& tree) {
  for (const dt::node port : tree.compatible("arm,pl011")) {
    const auto registers = tree.cpu_reg(port, 0);
    const auto interrupt = tree.interrupt(port, 0);
    const auto clock = tree.clock_rate(port, 0);
    if (registers && interrupt && clock)
      return uart{port, registers->address, *interrupt, *clock};
  }
  return std::nullopt;
}
// guide: end

// guide: show
void show(const dt::blob& tree) {
  std::println("{}", tree.root().text("model"));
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
  std::println(" of {}", port->interrupt.provider.text("compatible"));

  std::println("  clock {} Hz", port->clock_hz);

  for (const std::uint64_t buffer : {0x0010'0000, 0x3fff'f000})
    if (const auto bus = tree.dma_address(port->node, buffer, 0x2000))
      std::println("  8 KiB at {:#x}: DMA uses {:#x}", buffer, *bus);
    else
      std::println("  8 KiB at {:#x}: out of reach for DMA", buffer);
}
// guide: end

int main(int argc, char** argv) {
  if (argc < 2) {
    std::println("usage: devicetree_driver FILE.dtb...");
    return 1;
  }
  for (const char* name : std::span(argv, argv + argc).subspan(1)) {
    std::ostringstream all;
    if (!(all << std::ifstream(name, std::ios::binary).rdbuf())) {
      std::println("{}: cannot be read, or is empty", name);
      return 1;
    }
    const std::string bytes = all.str();
    const auto tree = dt::blob::parse(std::as_bytes(std::span(bytes)));
    if (!tree) {
      std::println("{}: {}", name, describe(tree.error()));
      return 1;
    }
    show(*tree);
  }
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the answer cannot be written"), 1;
}
