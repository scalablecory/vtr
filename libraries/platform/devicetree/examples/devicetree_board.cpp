// Says what a board is, from the device tree that its boot loader left in memory: model,
// processors, console, and the memory that is free. Takes .dtb files, and plays the boot
// loader with each.
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <print>
#include <span>
#include <vector>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

// `address` is the boot loader's pointer. No tree is larger than 2 MiB, the limit of Linux
// on 64-bit Arm, and that much can be read there.
void describe_board(const std::byte* address, dt::memory image) {
  const auto tree = dt::blob::at(address, 2 << 20);
  if (!tree) {
    std::println("  {}", describe(tree.error()));
    return;
  }
  std::println("  model    {}", tree->root().text("model"));

  std::array<dt::cpu, 16> cpus;
  const auto found = tree->cpus(cpus);
  for (const dt::cpu& cpu : found.listed)
    std::println("  cpu {:<4} {}, {}", cpu.id, cpu.node.text("compatible"), describe(cpu.state));
  if (!found.complete)
    std::println("  and more than this program can use");

  if (const auto console = tree->console())
    if (const auto registers = tree->cpu_reg(console->node, 0))
      std::println("  console  {} at {:#x}", console->node.text("compatible"), registers->address);

  const auto free = tree->usable_memory({{image, tree->where()}});
  if (!free) {
    std::println("  {}", describe(free.error()));
    return;
  }
  for (const dt::memory piece : *free)
    std::println("  free     {:#x} to {:#x}", piece.address, piece.end());
}

int main(int argc, char** argv) {
  for (const std::filesystem::path path : std::span(argv, argv + argc).subspan(1)) {
    std::vector<char> memory(2 << 20); // the tree, and whatever follows it
    std::ifstream(path, std::ios::binary).read(memory.data(), std::ssize(memory));
    std::println("{}", path.filename().string());
    describe_board(reinterpret_cast<const std::byte*>(memory.data()),
                   {.address = 0x8'0000, .size = 0x20'0000}); // where the program would lie
  }
}
