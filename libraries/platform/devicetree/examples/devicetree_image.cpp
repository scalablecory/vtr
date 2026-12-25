// The tree in an image without an operating system: found at the address that the boot
// loader passed, and asked where the memory is, before there is a heap to put it in.
#include <cstddef>
#include <optional>
#include <vtr/devicetree/devicetree.hpp>

// guide: image
namespace dt = vtr::devicetree;

// The tree at `address`, which an arm64 boot loader passes in register x0, if it is one.
std::optional<dt::blob> tree_at(const std::byte* address) {
  const auto tree = dt::blob::at(address, 2 << 20); // 2 MiB are mapped there
  return tree ? std::optional(*tree) : std::nullopt;
}

// The first bank of memory that the board has.
std::optional<dt::reg_entry> first_memory(const dt::blob& tree) {
  for (const dt::memory bank : tree.memory())
    return dt::reg_entry{bank.address, bank.size};
  return std::nullopt;
}
// guide: end
