// Damages a tree: cuts it short at every length, and inverts every byte of it in turn. Reads
// what `parse` still accepts. Takes a .dtb file.
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <map>
#include <print>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

// guide: read
struct tally {
  int read = 0;
  std::map<std::string_view, int> refused;

  void take(std::span<const std::byte> bytes) {
    const auto tree = dt::blob::parse(bytes);
    if (!tree) {
      ++refused[dt::describe(tree.error())];
      return;
    }
    tree->each_node([&](const dt::node& node) { // ask all there is to ask
      node.each_property([](const dt::property& p) { return p.string() || p.cell(0) || true; });
      (void)tree->cpu_reg(node, 0);
      (void)tree->interrupt(node, 0);
      (void)tree->clock_rate(node, 0);
      return true;
    });
    ++read;
  }
};
// guide: end

void print(std::string_view how, const tally& result) {
  std::println("{}: {} read", how, result.read);
  for (const auto& [why, times] : result.refused)
    std::println("  {:4} refused, {}", times, why);
}

int main(int argc, char** argv) {
  if (argc != 2) {
    std::println("usage: devicetree_damaged FILE.dtb");
    return 1;
  }
  const char* name = argv[1];
  std::ostringstream all;
  if (!(all << std::ifstream(name, std::ios::binary).rdbuf())) {
    std::println("{}: cannot be read, or is empty", name);
    return 1;
  }
  std::string bytes = all.str();
  if (const auto tree = dt::blob::parse(std::as_bytes(std::span(bytes))); !tree) {
    std::println("{}: {}", name, describe(tree.error())); // it is damaged already
    return 1;
  }

  // guide: damage
  tally cut;
  for (std::size_t size = 0; size < bytes.size(); ++size)
    cut.take(std::as_bytes(std::span(bytes).first(size)));
  print("cut short", cut);

  tally wrong;
  for (char& byte : bytes) {
    byte = static_cast<char>(~byte);
    wrong.take(std::as_bytes(std::span(bytes)));
    byte = static_cast<char>(~byte);
  }
  print("one byte wrong", wrong);
  // guide: end
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the answer cannot be written"), 1;
}
