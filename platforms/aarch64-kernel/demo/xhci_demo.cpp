// USB through xHCI on QEMU's virt (phase 13f, decision 0091): qemu-xhci on the PCIe host,
// placed by pci::assign, its BAR 0 mapped, its interrupt by MSI-X (MSI, then INTx, when a
// function offers less), DMA through the host's identity domain (coherent), and the
// hal/xhci driver over it with the USB core's enumeration and class drivers. The test's
// --device arguments put devices on its ports; the demo resets each connected root port
// in turn and enumerates what it finds:
// - default: usb-net (CDC-ECM) brought up, and an ARP exchange with QEMU's user network
//   gateway (both bulk directions, the DMA, the interrupt); a usb-storage on a USB 3 port
//   enumerated at super speed, and no more;
// - VTR_XHCI_STORAGE: a stick on a root port, checked by storage_check.hpp;
// - VTR_XHCI_KBD: usb-kbd (HID boot keyboard): keys the test types through the monitor
//   (sendkey) arrive as characters;
// - VTR_XHCI_HUB: usb-hub with usb-net behind its port 1 (a route string, the hub's slot
//   fields): ARP through the hub;
// - VTR_XHCI_HOTPLUG: usb-hub with a device on its port 1, watched by usb::hub_watcher; the
//   test's monitor commands put a second one on port 3 and exchange the first for a
//   usb-net, which answers ARP;
// - VTR_XHCI_WATCH: the root ports watched by usb::root_watcher, a stick put in and a usb-kbd
//   pulled out by the test's monitor commands (watching.hpp).
// ECM's receive and try_transmit are caught (catching.hpp): a failure is printed and the
// demo fails. Before the ARP a frame over the segment size and a receive into an empty
// lease show the catches hold (each invalid_argument).
#include "catching.hpp"

#include <algorithm>
#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/pci/pcie.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/recovery.hpp>
#include <vtr/xhci/xhci.hpp>
#ifdef VTR_XHCI_KBD
#include "typing.hpp"
#endif
#ifdef VTR_XHCI_STORAGE
#include "storage_check.hpp"
#endif
#ifdef VTR_XHCI_HUB
#include <vtr/usb/hub.hpp>
#endif
#ifdef VTR_XHCI_HOTPLUG
#include <vtr/usb/hub_watch.hpp>
#endif
#ifdef VTR_XHCI_WATCH
#include "watching.hpp"
#endif

namespace {
using namespace vtr;
using ull = unsigned long long;
using bus = regs::mmio_bus<>;
using dma_t = platform::identity_dma;
using host_t = xhci::host<bus, dma_t>;
using ecm_t = usb::cdc::ecm_device<host_t, exec::executor, 8>;
using cfg = platform::config_access;

constexpr unsigned usb_line = 4;
// 4 KiB slots: an ECM receive at high speed needs 2.5 KiB (receive_room: the segment in
// whole 512-byte packets and one more). From the system pages on first use (decision 0113
// item 7).
paged_buffer_pool<> pool{4096};
pci::topology<16> topo;
host_t hc;
// The class drivers lend the controller their own members, which one that does not halt may
// write to for good (vtr/xhci/xhci.hpp, "Quarantine"): static storage, never a task's frame.
#ifdef VTR_XHCI_KBD
std::optional<usb::hid::keyboard<host_t, exec::executor>> keys;
#endif
#ifdef VTR_XHCI_STORAGE
std::optional<usb::msc::legacy::disk<host_t, exec::executor>> stick;
#endif
#ifdef VTR_XHCI_WATCH
std::optional<usb::msc::disk<host_t, exec::executor>> put_in;
alignas(64) std::byte first_block[4096];
#endif
std::optional<ecm_t> nic;
bool level = false; // INTx: rearm after each service
bool done_ok = false;

task<void> service(exec::interrupt_source& irq, io::cancel_token stop) {
  for (;;) {
    auto r = co_await irq.wait(usb_line, stop);
    hc.poll();
    if (level)
      platform::rearm_irq(usb_line);
    if (!r)
      co_return;
  }
}

// Wakes the event loop, which polls the driver, for what no interrupt announces; a bound
// that starts during a sleep is seen when it ends, a second late at most.
task<void> bounds(exec::executor& ex, io::cancel_token stop) {
  while (!stop.requested())
    co_await io::pause_until(ex, std::min(hc.next_due(), ex.now() + time::seconds(1)), stop);
}

const char* speed_name(usb::speed s) {
  return s == usb::speed::super  ? "super"
         : s == usb::speed::high ? "high"
         : s == usb::speed::full ? "full"
                                 : "low";
}

void put16(std::byte* p, std::uint16_t v) {
  p[0] = static_cast<std::byte>(v >> 8);
  p[1] = static_cast<std::byte>(v);
}

task<bool> arp(ecm_t& e, exec::executor& ex) {
  const io::mac_address me = e.mac();
  constexpr std::uint8_t my_ip[4] = {10, 0, 2, 15}, gateway[4] = {10, 0, 2, 2};
  for (int attempt = 0; attempt < 5; ++attempt) {
    lease out = pool.try_acquire();
    std::byte* f = out.append(60).data();
    std::memset(f, 0, 60);
    std::memset(f, 0xff, 6);
    std::memcpy(f + 6, me.bytes.data(), 6);
    put16(f + 12, 0x0806);
    put16(f + 14, 1);
    put16(f + 16, 0x0800);
    f[18] = std::byte{6};
    f[19] = std::byte{4};
    put16(f + 20, 1);
    std::memcpy(f + 22, me.bytes.data(), 6);
    std::memcpy(f + 28, my_ip, 4);
    std::memcpy(f + 38, gateway, 4);
    if (!demo::transmit("xhci", e, std::move(out)))
      co_return false;
    io::cancel_source src;
    exec::executor::deadline dl(ex, src, ex.now() + time::seconds(1));
    for (;;) {
      auto c = co_await demo::receive("xhci", e, pool.try_acquire(), src.token());
      if (!c.status && demo::device_threw.kind != io::testing::thrown::none)
        co_return false; // printed where it was caught
      if (!c.status)
        break;
      const auto b = c.buffer.bytes();
      if (b.size() >= 42 && b[12] == std::byte{0x08} && b[13] == std::byte{0x06} &&
          b[21] == std::byte{2} && std::memcmp(b.data() + 28, gateway, 4) == 0) {
        platform::print("xhci: ARP reply from 10.0.2.2 at %02x:%02x:%02x:%02x:%02x:%02x\n",
                        std::to_integer<unsigned>(b[22]), std::to_integer<unsigned>(b[23]),
                        std::to_integer<unsigned>(b[24]), std::to_integer<unsigned>(b[25]),
                        std::to_integer<unsigned>(b[26]), std::to_integer<unsigned>(b[27]));
        co_return true;
      }
    }
  }
  co_return false;
}

[[maybe_unused]] void describe(const usb::device& d, unsigned port) {
  platform::print("xhci: port %u: device %04x:%04x class %02x at address %u (slot %u), %s "
                  "speed, EP0 %u bytes\n",
                  port, d.descriptor.vendor, d.descriptor.product, d.descriptor.device_class,
                  d.address, hc.slot_of(d.address), speed_name(d.speed), d.ep0.max_packet);
}

// ECM on an enumerated device: start it and ARP. True if the reply came.
[[maybe_unused]] task<bool> network(exec::executor& ex, usb::device& d, lease scratch) {
  auto f = co_await usb::cdc::find_function(hc, ex, d, scratch, {});
  if (!f) {
    platform::print("xhci: no CDC-ECM function (%d)\n", static_cast<int>(f.error()));
    co_return false;
  }
  ecm_t& e = nic.emplace(hc, ex);
  if (auto st = co_await e.start(d, *f, std::move(scratch), {}); !st) {
    platform::print("xhci: ECM start failed (%d)\n", static_cast<int>(st.error()));
    co_return false;
  }
  const auto m = e.mac();
  platform::print("xhci: ECM MAC %02x:%02x:%02x:%02x:%02x:%02x, MTU %u\n", m.bytes[0], m.bytes[1],
                  m.bytes[2], m.bytes[3], m.bytes[4], m.bytes[5], e.capabilities().mtu);
  bool ok = false;
  if (co_await demo::ecm_catches_hold("xhci", e, pool.try_acquire()))
    ok = co_await arp(e, ex);
  (void)co_await e.detach({});
  co_return ok;
}

#ifdef VTR_XHCI_HOTPLUG
using hub_t = usb::hub_device<host_t, exec::executor, paged_buffer_pool<>>;

// Enumerates what the hub's ports get, at address 1 + port, and runs ARP on a usb-net.
struct plugged {
  exec::executor* ex;
  hub_t* hub;
  bool answered = false;
  unsigned gone = 0;

  task<bool> connected(std::uint8_t port, io::cancel_token stop) {
    usb::device d;
    lease scratch = pool.try_acquire();
    const auto address = static_cast<std::uint8_t>(1 + port);
    if (auto r = co_await hub->enumerate_port(port, address, scratch, d, stop); !r) {
      platform::print("xhci: hub port %u: enumeration failed (%d)\n", port,
                      static_cast<int>(r.error()));
      co_return false;
    }
    platform::print("xhci: hub port %u: %04x:%04x connected, slot %u\n", port, d.descriptor.vendor,
                    d.descriptor.product, hc.slot_of(d.address));
    if (d.descriptor.device_class == 2) // communications: usb-net
      answered = co_await network(*ex, d, std::move(scratch));
    co_return true;
  }
  task<void> disconnected(std::uint8_t port) {
    ++gone;
    platform::print("xhci: hub port %u: disconnected\n", port);
    co_return;
  }
};

using hub_watch_t = usb::hub_watcher<hub_t, plugged>;

task<void> watch(hub_watch_t& w, io::cancel_token stop) {
  const io::error end = co_await w.run(stop);
  if (end != io::error::canceled)
    platform::print("xhci: the hub is lost (%d)\n", static_cast<int>(end));
}

// Watches the hub until the devices are as the test's commands leave them: something on
// port 3, and a usb-net in the place of port 1's first device.
task<bool> hotplug(exec::executor& ex, usb::device& d) {
  hub_t hub(hc, ex, pool);
  if (auto r = co_await hub.start(d, {}); !r) {
    platform::print("xhci: hub start failed (%d)\n", static_cast<int>(r.error()));
    co_return false;
  }
  plugged sink{&ex, &hub};
  hub_watch_t w(hub, sink);
  io::cancel_source stop;
  exec::task_scope s(ex);
  s.spawn(watch(w, stop.token()));
  const auto end = ex.now() + time::seconds(30);
  bool ready = false;
  const auto both = static_cast<std::uint16_t>((1u << 1) | (1u << 3));
  while (!(sink.answered && w.taken() == both) && ex.now() < end) {
    co_await ex.sleep_for(time::milliseconds(20));
    if (!ready && w.taken() == 1u << 1) {
      ready = true;
      platform::print("xhci: hub watched, port 1 in use\n");
    }
  }
  stop.request_cancel();
  co_await s.join();
  platform::print("xhci: hot-plug: %llu connected, %u gone, %llu read errors, %s\n",
                  static_cast<ull>(w.stats().connects), sink.gone,
                  static_cast<ull>(w.stats().read_errors),
                  w.polling() ? "polling" : "from the status-change endpoint");
  co_return sink.answered&& w.taken() == both&& sink.gone == 1 && !w.polling();
}
#endif

#ifdef VTR_XHCI_WATCH
task<void> app(exec::executor& ex, exec::interrupt_source& irq) {
  io::cancel_source stop;
  exec::task_scope s(ex);
  s.spawn(service(irq, stop.token()));
  s.spawn(bounds(ex, stop.token()));
  done_ok =
      co_await demo::watched_ports(hc, ex, put_in.emplace(hc, ex), first_block, pool.try_acquire());
  stop.request_cancel();
  co_await s.join();
}
#else
task<void> app(exec::executor& ex, exec::interrupt_source& irq) {
  io::cancel_source stop;
  exec::task_scope s(ex);
  s.spawn(service(irq, stop.token()));
  s.spawn(bounds(ex, stop.token()));
  bool ok = false;
  bool storage_seen = false;
  std::uint8_t next_address = 1;
  // Let the ports settle (a USB 3 link trains; a USB 2 connection shows).
  co_await ex.sleep_for(time::milliseconds(200));
#ifdef VTR_XHCI_STORAGE
  const auto any = [] {
    for (unsigned p = 1; p <= hc.ports(); ++p)
      if (hc.port(p).connected)
        return true;
    return false;
  };
  if (!any())
    platform::print("xhci: waiting for a stick\n");
  for (const auto end = ex.now() + time::seconds(20); !any() && ex.now() < end;)
    co_await ex.sleep_for(time::milliseconds(100));
#endif
  for (unsigned p = 1; p <= hc.ports(); ++p) {
    if (!hc.port(p).connected)
      continue;
    auto view = hc.root_port(p);
    auto spd = co_await usb::reset_root_port(view, ex, {}, time::milliseconds(100));
    if (!spd) {
      platform::print("xhci: port %u reset failed (%d)\n", p, static_cast<int>(spd.error()));
      continue;
    }
    lease scratch = pool.try_acquire();
    usb::device d;
    const std::uint8_t address = next_address++;
    if (auto r = co_await usb::enumerate(hc, ex, *spd, address, scratch, d, {}); !r) {
      platform::print("xhci: port %u enumeration failed (%d)\n", p, static_cast<int>(r.error()));
      continue;
    }
    describe(d, p);
#if defined(VTR_XHCI_KBD)
    ok |= co_await demo::typed_vtr("xhci", hc, ex, keys.emplace(hc, ex), d, std::move(scratch));
#elif defined(VTR_XHCI_HOTPLUG)
    scratch.reset();
    if (d.descriptor.device_class == usb::class_hub)
      ok = co_await hotplug(ex, d);
#elif defined(VTR_XHCI_STORAGE)
    ok |= co_await demo::check_stick("xhci", hc, ex, stick.emplace(hc, ex), d, std::move(scratch));
#elif defined(VTR_XHCI_HUB)
    if (d.descriptor.device_class != usb::class_hub)
      continue;
    usb::hub_device<host_t, exec::executor, paged_buffer_pool<>> hub(hc, ex, pool);
    if (auto r = co_await hub.start(d, {}); !r) {
      platform::print("xhci: hub start failed (%d)\n", static_cast<int>(r.error()));
      continue;
    }
    platform::print("xhci: hub with %u ports on port %u\n", hub.ports(), p);
    for (std::uint8_t hp = 1; hp <= hub.ports() && !ok; ++hp) {
      usb::device fd;
      if (!co_await hub.enumerate_port(hp, next_address++, scratch, fd, {}))
        continue;
      platform::print("xhci: behind hub port %u: ", hp);
      describe(fd, p);
      ok = co_await network(ex, fd, std::move(scratch));
      scratch = pool.try_acquire();
    }
#else
    if (d.descriptor.device_class == 0 && d.speed == usb::speed::super &&
        d.descriptor.vendor == 0x46f4) { // QEMU's usb-storage
      storage_seen = true;
      continue;
    }
    ok |= co_await network(ex, d, std::move(scratch));
#endif
  }
#if !defined(VTR_XHCI_KBD) && !defined(VTR_XHCI_HUB) && !defined(VTR_XHCI_HOTPLUG) &&              \
    !defined(VTR_XHCI_STORAGE)
  platform::print("xhci: usb-storage %s\n", storage_seen ? "enumerated at super speed" : "absent");
#else
  (void)storage_seen;
#endif
  done_ok = ok;
  stop.request_cancel();
  co_await s.join();
}
#endif

// MSI-X (entry 0), then MSI, then INTx; the method's name, or nullptr.
const char* bind_interrupt(cfg& c, std::size_t i) {
  const auto& n = topo[i];
  pci::device<cfg> d(c, n.addr);
  pci::msix_info x;
  if (d.read_msix(x) && x.table_fits(d.read_bar(x.table_bar))) {
    const auto& tb = n.bar[x.table_bar];
    const auto tp = platform::pci_bridge().to_phys(bus_addr{tb.base + x.table_offset},
                                                   std::uint64_t{x.table_size} * 16);
    auto* table = tp ? static_cast<volatile std::uint32_t*>(
                           platform::map_mmio(*tp, std::uint64_t{x.table_size} * 16))
                     : nullptr;
    if (table) {
      const auto msg = platform::msi_for_line(usb_line);
      pci::write_msix_entry(table, 0, msg.address.value, msg.data);
      d.enable_msix(x, true);
      return "MSI-X";
    }
  }
  pci::msi_info m;
  if (d.read_msi(m)) {
    const auto msg = platform::msi_for_line(usb_line);
    if (d.enable_msi(m, msg.address, msg.data))
      return "MSI";
  }
  const auto route = topo.intx(i);
  if (route && platform::pci_bind_intx(*route, usb_line)) {
    level = true;
    return "INTx";
  }
  return nullptr;
}
} // namespace

int vtr::platform::app_main() noexcept {
  cfg c = platform::pci_config();
  if (!platform::pci_host()) {
    print("xhci: no PCIe host bridge in the tree\n");
    return 1;
  }
  const auto res = pci::assign(c, platform::pci_resources(), topo);
  std::optional<std::size_t> found;
  for (std::size_t i = 0; i < topo.size(); ++i)
    if (topo[i].class_code == 0x0c0330 && !found)
      found = i;
  if (!res.complete() || !found || !topo[*found].complete()) {
    print("xhci: no xHCI controller placed on the PCIe host\n");
    return 1;
  }
  const auto& n = topo[*found];
  const auto& b0 = n.bar[0];
  const auto phys = platform::pci_bridge().to_phys(bus_addr{b0.base}, b0.size);
  if (!phys || !platform::map_mmio(*phys, b0.size)) {
    print("xhci: BAR 0 cannot be mapped\n");
    return 1;
  }
  pci::device<cfg> d(c, n.addr);
  d.set_command(pci::cmd::memory | pci::cmd::bus_master);
  auto dma = platform::pci_dma();
  if (!dma) {
    print("xhci: no DMA domain for PCI functions\n");
    return 1;
  }
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  const char* how = bind_interrupt(c, *found);
  if (auto r = hc.init(bus(phys->value), b0.size, *dma, time::clock_ref(clock)); !r) {
    print("xhci: init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  unsigned usb3 = 0;
  for (unsigned p = 1; p <= hc.ports(); ++p)
    usb3 += hc.port_major(p) == 3;
  print("xhci: %04x:%04x at %02x:%02x.%u, %u ports (%u USB 3), %u slots, %u-byte contexts, "
        "%u scratchpads, interrupts by %s\n",
        n.vendor, n.device_id, n.addr.bus, n.addr.device, n.addr.function, hc.ports(), usb3,
        hc.slots_enabled_limit(), hc.context_bytes(), hc.scratchpads(), how ? how : "polling");
  platform::idle_source idle;
  exec::run(ex, app(ex, irq), idle, irq, hc);
  const auto& s = hc.stats();
  print("xhci: %llu transfers, %llu TDs, %llu commands, %llu short packets, %llu stalls, "
        "%llu cancels, %llu stray events\n",
        static_cast<ull>(s.transfers), static_cast<ull>(s.tds), static_cast<ull>(s.commands),
        static_cast<ull>(s.short_packets), static_cast<ull>(s.stalls), static_cast<ull>(s.cancels),
        static_cast<ull>(s.stray_events));
  hc.shutdown();
  if (!done_ok || demo::device_threw.kind != io::testing::thrown::none)
    return 1;
  print("xhci demo ok\n");
  return 0;
}
