// Reads what a platform needs from a device tree shaped like QEMU's `virt` machine: RAM,
// the console UART, the interrupt controller and the CPUs.
#include "../tests/fdt_builder.hpp"

#include <cstdio>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

int main() {
  const auto bytes = dt::testing::virt_like();
  const auto b = dt::blob::parse(std::span<const std::byte>(bytes.data(), bytes.size()));
  if (!b) {
    std::printf("%.*s\n", static_cast<int>(dt::describe(b.error()).size()),
                dt::describe(b.error()).data());
    return 1;
  }
  b->each_node([](const dt::node& n) {
    const auto type = n.find("device_type");
    if (type && type->string() == std::string_view("memory"))
      if (const auto r = n.reg(0))
        std::printf("memory at 0x%llx, %llu MiB\n", static_cast<unsigned long long>(r->address),
                    static_cast<unsigned long long>(r->size >> 20));
    return true;
  });
  if (const auto c = b->find_path("/chosen"))
    if (const auto p = c->find("stdout-path"))
      if (const auto s = p->string())
        if (const auto uart = b->find_path(*s))
          std::printf("console %.*s at 0x%llx\n", static_cast<int>(s->size()), s->data(),
                      static_cast<unsigned long long>(uart->reg(0)->address));
  b->each_compatible("arm,cortex-a15-gic", [](const dt::node& n) {
    std::printf("GICv2 distributor 0x%llx, CPU interface 0x%llx\n",
                static_cast<unsigned long long>(n.reg(0)->address),
                static_cast<unsigned long long>(n.reg(1)->address));
    return false;
  });
  unsigned cpus = 0;
  if (const auto c = b->find_path("/cpus"))
    c->each_child([&](const dt::node&) { return ++cpus, true; });
  std::printf("%u cpu(s)\n", cpus);
  return 0;
}
