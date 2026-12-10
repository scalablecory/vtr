// Fuzzes the flattened device tree reader: parse, then every accessor over every node
// (paths, compatibles, phandles, reg with the parent's cells, strings), which must stay in
// bounds and terminate on whatever parse accepted.
#include <cstdint>
#include <span>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const auto b =
      dt::blob::parse(std::span<const std::byte>(reinterpret_cast<const std::byte*>(data), size));
  if (!b)
    return 0;
  std::size_t nodes = 0;
  b->each_node([&](const dt::node& n) {
    ++nodes;
    n.each_property([&](const dt::property& p) {
      (void)p.string();
      (void)p.has_string("arm,pl011");
      (void)p.number(0, 2);
      if (p.value.size() > size)
        __builtin_trap();
      return true;
    });
    for (std::size_t i = 0; i < 4; ++i) {
      (void)n.reg(i);
      (void)n.range(i);
    }
    (void)n.phandle();
    n.each_child([](const dt::node&) { return true; });
    return nodes < 4096;
  });
  if (nodes > size) // every node is at least one token in the input
    __builtin_trap();
  (void)b->find_path("/chosen");
  (void)b->find_path("/cpus/cpu@0");
  (void)b->by_phandle(1);
  return 0;
}
