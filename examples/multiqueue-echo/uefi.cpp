// One VirtIO queue pair per core (decision 0037): a bootable image, x86-64 or AArch64,
// that starts every core, gives each its own receive/transmit pair of the virtio-net
// device (VIRTIO_NET_F_MQ), its own buffer pool, executor and MSI-X vector, and echoes UDP
// on each core independently: a datagram to port 7 of 192.168.100.2 comes back from the
// core whose queue it arrived on, the frame turned around in place. Any core answers ARP
// for the address. A datagram to port 9 stops every core; each then reports how many
// datagrams it echoed, and the image exits.
//
// Flow steering is the host's: QEMU's multiqueue tap delivers a new flow to a queue by
// its hash and then keeps it on the queue the guest answered from, so each core sees a
// share of the flows and nothing moves packets between cores.
#include "echo.hpp"

#include <atomic>
#include <vtr/allocators/pages.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>

using namespace vtr;

namespace {
constexpr unsigned max_pairs = 4;
// Every pair's two queues and the control queue (M3 review M3A-1).
using transport_type = virtio::basic_pci_transport<2 * max_pairs + 1>;
using nic_type = virtio::net_device<transport_type, platform::identity_dma, max_pairs>;
constexpr unsigned rx_line = 0;   // each core's own line 0
constexpr unsigned stop_line = 1; // the stop doorbell, rung by interrupt_core

// Per core: its receive pool (256 posted to the device, one per descriptor with
// MRG_RXBUF, and more to swap in; slabs from the system pages as the core uses them,
// decision 0113 item 7), its counts.
struct per_core : mq_echo::counts {
  paged_buffer_pool<> pool{2048};
  std::uint64_t device_irqs = 0;
  bool started = false;
};
per_core cores_state[max_pairs];
nic_type nic;
transport_type transport;
unsigned pairs = 1, expected = 1;
std::atomic<bool> stopping{false};
std::atomic<unsigned> ready{0}, finished{0};

// The stop datagram seen: every core's doorbell, this one's included (its watch_stop
// sleeps on it too).
void ring_stop() noexcept {
  if (!stopping.exchange(true, std::memory_order_acq_rel))
    for (unsigned i = 0; i < expected; ++i)
      (void)platform::interrupt_core(i, stop_line);
}

// Ends this core's run when any core has seen the stop datagram: a core's cancel source
// is its own, so the core that saw it rings each core's stop doorbell (M3 review M3A-6:
// no polling). A ring before the wait is latched, so none is lost.
task<void> watch_stop(exec::interrupt_source& irq, io::cancel_source& stop) {
  while (!stopping.load(std::memory_order_acquire))
    (void)co_await irq.wait(stop_line);
  stop.request_cancel();
}

task<void> serve(exec::executor& ex, exec::interrupt_source& irq, nic_type::net_queue& q,
                 per_core& c) {
  io::cancel_source stop;
  exec::task_scope s(ex);
  s.spawn(mq_echo::echo(ex, q, c.pool, static_cast<mq_echo::counts&>(c), &ring_stop, stop.token()));
  s.spawn(watch_stop(irq, stop));
  co_await s.join();
}

// Every core, the boot core included: its pair, its interrupt line, its executor.
void run_core(unsigned core) noexcept {
  auto& c = cores_state[core];
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  auto& q = nic.queue(core);
  if (core != 0 && !q.start(c.pool))
    platform::print("core %u: queue start failed\n", core);
  // This core's MSI-X entry (pair i's receive vector is i) names this core.
  if (!transport.set_msix(core, lines.message_for(rx_line)))
    platform::print("core %u: no MSI-X entry\n", core);
  c.started = true;
  // The last core to set up says so; the test sends nothing before.
  if (ready.fetch_add(1, std::memory_order_acq_rel) + 1 == expected)
    platform::print("mq echo ready on %u cores\n", expected);
  platform::idle_source idle;
  exec::run(ex, serve(ex, irq, q, c), idle, irq, q);
  c.device_irqs = platform::interrupts_taken().device; // this core's
  lines.set_sink(nullptr);
  finished.fetch_add(1, std::memory_order_acq_rel);
}

struct found_device {
  bool found = false;
  pci::address addr{};
};
} // namespace

int vtr::platform::app_main() noexcept {
  platform::config_access cfg = platform::pci_config();
  found_device dev;
  pci::enumerate(cfg, [&](pci::device<platform::config_access>& d) {
    if (!dev.found && d.vendor() == virtio::pci_vendor &&
        (d.device_id() == virtio::pci_device_net_modern ||
         d.device_id() == virtio::pci_device_net_transitional))
      dev = {true, d.addr()};
  });
  if (!dev.found) {
    platform::print("no virtio-net device\n");
    return 1;
  }
  pci::device<platform::config_access> pdev(cfg, dev.addr);
  if (!transport.probe(pdev, platform::pci_bridge(), platform::mmio{})) {
    platform::print("virtio-net: no modern interface\n");
    return 1;
  }
  auto dma_mem = alloc::pages_provider::allocate(nic_type::memory_needed(256), 4096);
  if (!dma_mem)
    return 1;
  platform::identity_dma dma;
  virtio::net_config nc;
  nc.rx_vector = 0; // pair i: entry i
  nc.checksum_offload = false;
  if (auto r = nic.init(transport, dma, *dma_mem, cores_state[0].pool, nc); !r) {
    platform::print("virtio-net: init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  // As many cores as pairs: the device's pair count bounds the cores that get one.
  const unsigned want = platform::cores() < nic.pairs() ? platform::cores() : nic.pairs();
  expected = want; // before any core starts: they read it
  pairs = platform::start_cores(want, &run_core);
  platform::print("mq echo: %u queue pairs, %u cores, %u started\n", nic.pairs(), platform::cores(),
                  pairs);
  if (pairs != want)
    return 1;
  run_core(0); // the boot core serves pair 0
  // The cores stop together (watch_stop); each counts itself out.
  const auto deadline = platform::clock{}.now() + time::seconds(10);
  while (finished.load(std::memory_order_acquire) < pairs && platform::clock{}.now() < deadline)
    platform::cpu::pause();
  std::uint64_t total = 0;
  bool every_core = true;
  for (unsigned i = 0; i < pairs; ++i) {
    const auto& c = cores_state[i];
    const auto& s = nic.queue(i).stats();
    platform::print(
        "core %u: echoed %llu, arp %llu, other %llu, tx_full %llu, pool_empty %llu, "
        "rx %llu, tx %llu, device irqs %llu\n",
        i, static_cast<unsigned long long>(c.echoed),
        static_cast<unsigned long long>(c.arp_replies), static_cast<unsigned long long>(c.other),
        static_cast<unsigned long long>(c.tx_full), static_cast<unsigned long long>(c.pool_empty),
        static_cast<unsigned long long>(s.rx_frames), static_cast<unsigned long long>(s.tx_frames),
        static_cast<unsigned long long>(c.device_irqs));
    total += c.echoed;
    // Served, and woken by its own pair's interrupts (not only by its 20 ms stop check).
    every_core = every_core && c.echoed > 0 && c.device_irqs > 0;
  }
  platform::print("mq echo: %llu echoed, %s\n", static_cast<unsigned long long>(total),
                  every_core ? "every core served" : "a core served nothing");
  nic.shutdown();
  return finished.load() == pairs && every_core ? 0 : 1;
}
