// An SD card behind a PCI SD host controller with ADMA2, on QEMU's virt: sdhci-pci on the PCIe
// host, placed by pci::assign, its BAR 0 mapped, its interrupt by INTx (it has no MSI), DMA
// through the host's identity domain (coherent), and hal/sdhci's driver over it with
// adma2.hpp, the card raised to high speed. The checks are sd_check.hpp's, as on the Pi 3B's
// controller (sd_demo.cpp), so the same reads and writes go by programmed I/O there and by DMA
// here. The demo fails when a request went through the data port.
#include "sd_check.hpp"

#include <array>
#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/pci/pcie.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sdhci/adma2.hpp>
#include <vtr/sdhci/sdhci.hpp>

namespace {
using namespace vtr;
using plain_bus = regs::mmio_bus<>;
using dma_t = platform::identity_dma;
using bus = sdhci::adma2<plain_bus, dma_t>;
using host_t = sdhci::host<bus>;
using card_t = sd::high_speed_card<host_t, exec::executor>;
using ull = unsigned long long;

constexpr unsigned sd_line = 4;
constexpr std::uint32_t sd_host_class = 0x0805; // base class and subclass
constexpr std::uint32_t request_bytes = 65536;  // sd::card's largest
paged_buffer_pool<> pool{request_bytes};
pci::topology<16> topo;
host_t hc;
// Static, as the driver is: a controller that does not stop may read it for good.
alignas(8) std::array<std::byte, sdhci::adma2_table_bytes(request_bytes)> table;
int exit_status = 1;

task<void> service(exec::interrupt_source& irq, io::cancel_token stop) {
  for (;;) {
    auto r = co_await irq.wait(sd_line, stop);
    hc.poll();
    platform::rearm_irq(sd_line);
    if (!r)
      co_return;
  }
}

task<void> app(exec::executor& ex, exec::interrupt_source& irq, time::clock_ref clock) {
  io::cancel_source stop;
  exec::task_scope s(ex);
  s.spawn(service(irq, stop.token()));
  card_t card(hc, ex);
  exit_status = static_cast<int>(co_await sd_demo::run(card, hc, pool, &platform::print, clock));
  stop.request_cancel();
  co_await s.join();
}

bool all_by_dma() {
  const auto& moved = hc.dma_stats();
  platform::print("sd: %llu requests by ADMA2, %llu by the port, %llu ADMA errors, %llu leases "
                  "kept\n",
                  static_cast<ull>(moved.transfers), static_cast<ull>(moved.by_port),
                  static_cast<ull>(moved.errors), static_cast<ull>(moved.kept));
  return moved.transfers != 0 && moved.by_port == 0 && moved.errors == 0;
}

std::optional<std::size_t> place_controller(platform::config_access& config) {
  const auto placed = pci::assign(config, platform::pci_resources(), topo);
  for (std::size_t i = 0; i < topo.size(); ++i)
    if (topo[i].class_code >> 8 == sd_host_class && placed.complete() && topo[i].complete())
      return i;
  return std::nullopt;
}
} // namespace

int vtr::platform::app_main() noexcept {
  auto config = platform::pci_config();
  const auto found = platform::pci_host() ? place_controller(config) : std::nullopt;
  if (!found) {
    print("sd: no SD host controller placed on the PCIe host\n");
    return 1;
  }
  const auto& n = topo[*found];
  const auto phys = platform::pci_bridge().to_phys(bus_addr{n.bar[0].base}, n.bar[0].size);
  auto dma = platform::pci_dma();
  if (!phys || !platform::map_mmio(*phys, n.bar[0].size) || !dma) {
    print("sd: BAR 0 cannot be mapped, or there is no DMA domain for PCI functions\n");
    return 1;
  }
  pci::device<platform::config_access>(config, n.addr)
      .set_command(pci::cmd::memory | pci::cmd::bus_master);
  platform::clock clock; // outlives hc's use of it (shut down below)
  if (auto r = hc.init(bus(plain_bus(phys->value), *dma, table), time::clock_ref(clock)); !r) {
    print("sd: SDHCI init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  print("sd: SDHCI %04x:%04x at %02x:%02x.%u, spec version %u, base clock %u Hz\n", n.vendor,
        n.device_id, n.addr.bus, n.addr.device, n.addr.function, hc.spec_version() + 1,
        hc.base_clock());
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  const auto route = topo.intx(*found);
  if (!route || !platform::pci_bind_intx(*route, sd_line)) {
    print("sd: INTx cannot be bound\n");
    return 1;
  }
  platform::idle_source idle;
  exec::run(ex, app(ex, irq, time::clock_ref(clock)), idle, irq, hc);
  const bool moved = all_by_dma();
  hc.shutdown();
  if (exit_status != 0 || !moved)
    return exit_status != 0 ? exit_status : 1;
  print("sd pci demo ok\n");
  return 0;
}
