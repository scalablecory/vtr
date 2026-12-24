// Says what a board is, from the device tree that its firmware hands over: model, memory,
// processors and console, for each .dtb file named on the command line.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <print>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

// The first string of a property, or "?".
std::string_view text(const dt::node& node, std::string_view name) {
  const auto property = node.find(name);
  return property ? property->string().value_or("?") : "?";
}

void describe_board(const dt::blob& tree) {
  std::println("  model    {}", text(tree.root(), "model"));

  std::uint64_t memory = 0;
  std::map<std::string_view, int> cpus; // how many of each kind
  tree.each_node([&](const dt::node& node) {
    if (text(node, "device_type") == "memory")
      for (std::size_t i = 0; const auto bank = node.reg(i); ++i)
        memory += bank->size;
    if (text(node, "device_type") == "cpu")
      ++cpus[text(node, "compatible")];
    return true; // go on to the next node
  });
  std::println("  memory   {} MiB", memory >> 20);
  for (const auto& [core, count] : cpus)
    std::println("  cpus     {} x {}", count, core);

  if (const auto chosen = tree.find_path("/chosen"))
    if (const auto console = tree.resolve(text(*chosen, "stdout-path")))
      if (const auto registers = tree.cpu_reg(*console, 0))
        std::println("  console  {} at {:#x}", text(*console, "compatible"), registers->address);
}

int main(int argc, char** argv) {
  for (const std::filesystem::path path : std::span(argv, argv + argc).subspan(1)) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
    std::println("{}", path.filename().string());
    if (!file) {
      std::println("  cannot be read");
      continue;
    }

    const auto tree = dt::blob::parse(std::as_bytes(std::span(bytes)));
    if (tree)
      describe_board(*tree);
    else
      std::println("  {}", dt::describe(tree.error()));
  }
}
