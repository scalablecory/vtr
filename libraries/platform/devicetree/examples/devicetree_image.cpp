// The tree in an image without an operating system: found at the address that the boot
// loader passed, and asked where the memory is, before there is a heap to put it in.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/devicetree/devicetree.hpp>

// guide: image
namespace dt = vtr::devicetree;

// The tree at `address`, which an arm64 boot loader passes in register x0.
std::optional<dt::blob> tree_at(const std::byte* address) {
  if (!address || reinterpret_cast<std::uintptr_t>(address) % 8 != 0)
    return std::nullopt;  // the loader has passed none
  std::uint32_t size = 0; // the second word of the tree, its high byte first
  for (int i = 4; i < 8; ++i)
    size = size << 8 | std::to_integer<std::uint32_t>(address[i]);
  if (size > 2u << 20)
    return std::nullopt; // larger than any real one, so this is no tree
  const auto tree = dt::blob::parse({address, size});
  return tree ? std::optional(*tree) : std::nullopt;
}

// The first bank of memory that the board has.
std::optional<dt::reg_entry> first_memory(const dt::blob& tree) {
  std::optional<dt::reg_entry> bank;
  tree.each_node([&](const dt::node& node) {
    const auto type = node.find("device_type");
    if (type && type->string() == "memory")
      bank = node.reg(0);
    return !bank;
  });
  return bank;
}
// guide: end
