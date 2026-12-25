// Fuzzes the flattened device tree reader: parse, then every accessor over every node
// (paths, compatibles, phandles, reg with the parent's cells, strings), which must stay in
// bounds and terminate on whatever parse accepted.
// The questions about the whole board must agree with each other too.
#include <array>
#include <cstdint>
#include <span>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

namespace {

// `walked` nodes were given by each_node, which stops at 4096.
void ask_board(const dt::blob& tree, std::size_t walked) {
  std::size_t all = 0, used = 0;
  for (const dt::node each : tree.nodes(dt::every)) {
    ++all;
    (void)each.text("model");
  }
  for (const dt::node each : tree.nodes())
    used += each.in_use();
  if (used > all || (walked < 4096 && walked != all))
    __builtin_trap();
  for (const dt::node each : tree.compatible("arm,pl011"))
    if (!each.compatible("arm,pl011"))
      __builtin_trap();

  std::array<dt::cpu, 4> room;
  const auto cpus = tree.cpus(room);
  for (std::size_t i = 1; i < cpus.listed.size(); ++i)
    if (cpus.listed[i].id == cpus.listed[i - 1].id)
      __builtin_trap();
  if (const auto console = tree.console())
    (void)tree.dma_address(console->node, 0x1000, 0x1000);

  // Free memory is in order, its pieces apart, and none of it is reserved.
  const dt::memory own[] = {{0x4000'0000, 0x20'0000}, tree.where()};
  const auto free = tree.usable_memory<8>(own);
  if (!free)
    return;
  const dt::memory* before = nullptr;
  for (const dt::memory& piece : *free) {
    if (piece.size == 0 || piece.end() < piece.address)
      __builtin_trap();
    if (before && before->end() >= piece.address)
      __builtin_trap();
    before = &piece;
    if (piece.address < own[0].end() && own[0].address < piece.end())
      __builtin_trap();
    for (std::size_t i = 0; i < 64; ++i) {
      const auto kept = tree.reservation(i);
      if (!kept)
        break;
      if (piece.address <= kept->address && kept->address < piece.end() && kept->size != 0)
        __builtin_trap();
    }
  }
}

} // namespace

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
    // The driver-facing lookups (each walks the tree: the first nodes only, so a large
    // input stays quick): translation through ranges, dma-ranges, interrupt and clock
    // specifiers through phandles, clock rates through providers.
    if (nodes <= 256) {
      for (std::size_t i = 0; i < 2; ++i) {
        (void)b->cpu_reg(n, i);
        (void)n.dma_range(i);
        if (const auto s = b->interrupt(n, i); s && s->count > 4)
          __builtin_trap();
        if (const auto s = b->clock(n, i); s && s->count > 4)
          __builtin_trap();
        (void)b->clock_rate(n, i);
      }
      (void)b->dma_address(n, 0x1000);
      // A PCI nexus's interrupt-map (three address cells, one interrupt cell).
      if (nodes <= 16) {
        const std::uint32_t unit[3] = {0x0800, 0, 0}, pin[1] = {1};
        if (const auto s = b->map_interrupt(n, unit, pin); s && s->count > 4)
          __builtin_trap();
      }
      (void)b->parent(n);
    }
    return nodes < 4096;
  });
  if (nodes > size) // every node is at least one token in the input
    __builtin_trap();
  (void)b->find_path("/chosen");
  (void)b->find_path("/cpus/cpu@0");
  (void)b->by_phandle(1);
  (void)b->resolve("serial0:115200n8");
  if (const auto chosen = b->find_path("/chosen"))
    if (const auto p = chosen->find("stdout-path"))
      if (const auto s = p->string())
        (void)b->resolve(*s);
  ask_board(*b, nodes);
  return 0;
}
