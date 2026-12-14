// The endpoint layer's own cost on the interrupt path, over the simulated RP1 (the model's
// dispatch included; on hardware each access is a PCIe round trip of about 2 us for a read,
// RP1 Peripherals 3.3.1.2): an acknowledge (one posted write) and a pending check (two
// reads), and a claim and release; GPIO's toggle and edge delivery.
#include "../tests/gpio_rig.hpp"

#include <vtr/bench/bench.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/rp1/rp1.hpp>
#include <vtr/rp1/testing/rp1_model.hpp>

namespace {
using sim = vtr::pci::testing::sim_config<4>;
using model = vtr::rp1::testing::rp1_model<4>;

struct msi_lines {
  [[nodiscard]] unsigned lines() const noexcept { return 64; }
  [[nodiscard]] vtr::machine::msi_message message_for(unsigned line) const noexcept {
    return {vtr::dma_addr{0x0800'0040}, line};
  }
};

struct rig {
  sim cfg;
  std::size_t port = add(cfg);
  model rp1{cfg, port, 0};
  vtr::pci::topology<4> topo;
  vtr::pci::device<sim> dev{cfg, {1, 0, 0}};
  vtr::rp1::chip<model::bus> chip;
  rig() {
    (void)vtr::pci::assign(cfg, {{}, {0, 0x1000'0000}, {}, 0, 8}, topo);
    const auto id = vtr::rp1::identify(dev);
    (void)chip.start(dev, *id, rp1.windows());
  }
  static std::size_t add(sim& s) {
    (void)s.add(sim::none, 0, 0, 0x14e4, 0x2712, 0x060000);
    const std::size_t p = s.add(sim::none, 1, 0, 0x14e4, 0x2712, 0x060400, 1);
    s.pcie(p, vtr::pci::port_type::root_port);
    return p;
  }
};
} // namespace

BENCHMARK("rp1: acknowledge and pending of a routed source", n) {
  static rig r;
  auto i2c = r.chip.claim(vtr::rp1::block_id::i2c0);
  (void)i2c->route(0, msi_lines{}, 1);
  unsigned seen = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    i2c->acknowledge(0);
    seen += *i2c->pending(0) ? 1 : 0;
  }
  vtr::bench::do_not_optimize(seen);
}

BENCHMARK("rp1: claim and release of a block", n) {
  static rig r;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto p = r.chip.claim(vtr::rp1::block_id::spi3);
    vtr::bench::do_not_optimize(p->id());
  }
}

// GPIO over the register model (tests/gpio_rig.hpp): a static pin's toggle (one store to
// RIO's XOR alias on hardware), and a poll that delivers one edge (PCIE_INTS, STATUS,
// IRQRESET, the acknowledge) to an armed pin's latch.
BENCHMARK("rp1 gpio: toggle of a static pin", n) {
  static rp1_tests::rig<> g;
  static auto pin = g.bank.take_output<17>(false);
  for (std::uint64_t i = 0; i < n; ++i)
    pin->toggle();
  vtr::bench::do_not_optimize(g.gm.wire(17));
}

BENCHMARK("rp1 gpio: a poll delivering one edge", n) {
  static rp1_tests::rig<> g;
  static auto pin = g.bank.take_input(4, vtr::gpio::pull::down);
  (void)pin->arm(vtr::gpio::edge::both);
  bool level = false;
  for (std::uint64_t i = 0; i < n; ++i) {
    level = !level;
    g.gm.drive(4, level);
    (void)g.bank.poll();
  }
  vtr::bench::do_not_optimize(level);
}

VTR_BENCH_MAIN
