// An RP1 behind a root port on the simulated bus, brought up as a Pi 5 composition would:
// enumerate and assign, identify, start, claim I²C0, route its interrupt to platform line 3,
// and handle one interrupt (poll the block, then acknowledge). On hardware the windows come
// from rp1::map_bars and the lines from the platform's MSI controller.
#include <cstdio>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/rp1/rp1.hpp>
#include <vtr/rp1/testing/rp1_model.hpp>

namespace {
using sim = vtr::pci::testing::sim_config<4>;

struct platform_lines { // the platform's MSI controller, as machine::interrupt_lines sees it
  [[nodiscard]] unsigned lines() const noexcept { return 64; }
  [[nodiscard]] vtr::machine::msi_message message_for(unsigned line) const noexcept {
    return {vtr::dma_addr{0xff'ffff'f000ull}, line};
  }
};
} // namespace

int main() {
  sim cfg;
  (void)cfg.add(sim::none, 0, 0, 0x14e4, 0x2712, 0x060000);
  const std::size_t port = cfg.add(sim::none, 1, 0, 0x14e4, 0x2712, 0x060400, 1);
  cfg.pcie(port, vtr::pci::port_type::root_port, 2, 4);
  vtr::rp1::testing::rp1_model<4> model(cfg, port, 0);
  vtr::pci::topology<4> topo;
  if (!vtr::pci::assign(cfg, {{}, {0, 0x1000'0000}, {}, 0, 8}, topo).complete())
    return 1;

  vtr::pci::device<sim> dev(cfg, {1, 0, 0});
  const auto id = vtr::rp1::identify(dev);
  if (!id)
    return 2;
  vtr::rp1::chip<decltype(model)::bus> rp1;
  if (!rp1.start(dev, *id, model.windows()))
    return 3;
  auto i2c = rp1.claim(vtr::rp1::block_id::i2c0);
  if (!i2c || !i2c->route(0, platform_lines{}, 3))
    return 4;

  model.set_source(7, true); // the I²C block raises its interrupt: one MSI
  const bool sent = model.msi_count() == 1 && model.msis()[0].data == 3;
  model.set_source(7, false); // the driver's poll() drains the block
  i2c->acknowledge(0);        // then unmasks the vector
  std::printf("rp1: I2C0 at system address %#llx, clock %u Hz, MSI %s, %u MSI-X entries\n",
              static_cast<unsigned long long>(i2c->system_address()), i2c->clock_hz(),
              sent ? "delivered" : "missing", rp1.msix_entries());
  return sent && model.msi_count() == 1 ? 0 : 5;
}
