// Boot-time code, measured so a regression (a walk gone quadratic) shows up: validating a
// virt-like tree, and the lookups the platform makes at boot.
#include "../tests/fdt_builder.hpp"

#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

BENCHMARK("devicetree: parse (validate) a virt-like tree", n) {
  const auto t = dt::testing::virt_like();
  for (std::uint64_t i = 0; i < n; ++i) {
    auto b = dt::blob::parse(std::span<const std::byte>(t.data(), t.size()));
    vtr::bench::do_not_optimize(b);
  }
}

BENCHMARK("devicetree: boot lookups (memory, stdout-path, GIC, timer)", n) {
  const auto t = dt::testing::virt_like();
  const auto b = *dt::blob::parse(std::span<const std::byte>(t.data(), t.size()));
  for (std::uint64_t i = 0; i < n; ++i) {
    std::uint64_t sum = 0;
    if (const auto m = b.find_path("/memory"))
      sum += m->reg(0)->address;
    if (const auto c = b.find_path("/chosen"))
      if (const auto p = c->find("stdout-path"))
        if (const auto u = b.find_path(*p->string()))
          sum += u->reg(0)->address;
    b.each_compatible("arm,cortex-a15-gic", [&](const dt::node& g) {
      sum += g.reg(1)->address;
      return false;
    });
    b.each_compatible("arm,armv8-timer", [&](const dt::node& g) {
      sum += *g.find("interrupts")->cell(1);
      return false;
    });
    vtr::bench::do_not_optimize(sum);
  }
}

VTR_BENCH_MAIN
