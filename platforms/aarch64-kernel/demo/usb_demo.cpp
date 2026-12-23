// USB on QEMU raspi3b (phase 13b): the DWC2 host controller (hal/dwc2) at the tree's
// address, its interrupt bound through the BCM2835 controller and its DMA through the
// tree's dma-ranges (the VideoCore bus view, non-coherent), with QEMU's usb-net on the
// root port. The demo resets the port, enumerates the function, finds its CDC-ECM
// configuration, brings it up (usb::cdc::ecm_device) and asks QEMU's user network for the
// gateway's MAC address with an ARP request; the reply proves both bulk directions,
// the device's DMA into and out of memory, and the interrupt path. The function's receive
// and try_transmit are caught (catching.hpp): a failure is printed and the demo fails.
// Before the ARP a frame over the segment size and a receive into an empty lease show the
// catches hold (each invalid_argument).
// With VTR_USB_DEMO_KBD the device is a boot keyboard, on the root port or on port 1 of a hub
// there, and keys the test types arrive as characters. That build's driver has split
// transactions, as a Pi 3B needs for a keyboard; QEMU's hub is full speed and needs none, so
// the run shows only that the driver works with the option.
#include "catching.hpp"

#include <cstring>
#include <optional>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#if defined(VTR_USB_DEMO_HUB) || defined(VTR_USB_DEMO_KBD)
#include <vtr/usb/hub.hpp>
#endif
#ifdef VTR_USB_DEMO_KBD
#include "typing.hpp"

#include <vtr/dwc2/splits.hpp>
#endif

namespace {
using namespace vtr;
using bus = regs::mmio_bus<>;
using dma_t = machine::linear_dma_domain<aarch64::noncoherent_memory>;
#ifdef VTR_USB_DEMO_KBD
using host_t = dwc2::host<dwc2::splits<bus>, dma_t>;
#else
using host_t = dwc2::host<bus, dma_t>;
using ecm_t = usb::cdc::ecm_device<host_t, exec::executor, 8>;
#endif

constexpr unsigned usb_line = 3;
// The pool's slots are 2048 bytes from 64-byte aligned memory, so cache-line aligned: a
// non-coherent domain's maintenance shares no line with other data. From the system pages
// on first use (decision 0113 item 7).
paged_buffer_pool<> pool{2048};
host_t hc;
bool arp_ok = false; // the exchange succeeded (with VTR_USB_DEMO_KBD, the keys arrived)

// The controller's interrupt: wakes this task, which lets the driver service the core
// before the (level-triggered) line is unmasked again.
task<void> service(exec::interrupt_source& irq, io::cancel_token stop) {
  for (;;) {
    auto r = co_await irq.wait(usb_line, stop);
    hc.poll();
    platform::rearm_irq(usb_line);
    if (!r)
      co_return;
  }
}

void describe(const usb::device& dev) {
  platform::print("usb: device %04x:%04x at address %u, %s speed, %u configurations\n",
                  dev.descriptor.vendor, dev.descriptor.product, dev.address,
                  dev.speed == usb::speed::high   ? "high"
                  : dev.speed == usb::speed::full ? "full"
                                                  : "low",
                  dev.descriptor.configurations);
}

#ifdef VTR_USB_DEMO_KBD
// The class driver lends the controller its own members, so it is not in a task's frame.
std::optional<usb::hid::keyboard<host_t, exec::executor>> keys;

task<void> app(exec::executor& ex, exec::interrupt_source& irq) {
  io::cancel_source stop;
  exec::task_scope s(ex);
  s.spawn(service(irq, stop.token()));
  usb::device root, behind;
  usb::hub_device<host_t, exec::executor, paged_buffer_pool<>> hub(hc, ex, pool);
  lease scratch = pool.try_acquire();
  usb::device* found = &root;
  auto speed = co_await usb::reset_root_port(hc, ex, {});
  io::result<void> r = speed ? co_await usb::enumerate(hc, ex, *speed, 1, scratch, root, {})
                             : io::result<void>(std::unexpected(speed.error()));
  if (r && root.descriptor.device_class == usb::class_hub) {
    describe(root);
    r = co_await hub.start(root, {});
    if (r)
      r = co_await hub.enumerate_port(1, 2, scratch, behind, {});
    found = &behind;
  }
  if (!r) {
    platform::print("usb: enumeration failed (%d)\n", static_cast<int>(r.error()));
  } else {
    describe(*found);
    arp_ok =
        co_await demo::typed_vtr("usb", hc, ex, keys.emplace(hc, ex), *found, std::move(scratch));
  }
  platform::print("usb: %llu packets by split transactions\n",
                  static_cast<unsigned long long>(hc.split_counts().packets));
  stop.request_cancel();
  co_await s.join();
}
#else
void put16(std::byte* p, std::uint16_t v) {
  p[0] = static_cast<std::byte>(v >> 8);
  p[1] = static_cast<std::byte>(v);
}

task<void> arp(ecm_t& e, exec::executor& ex, bool quiet = false) {
  const io::mac_address me = e.mac();
  constexpr std::uint8_t my_ip[4] = {10, 0, 2, 15}, gateway[4] = {10, 0, 2, 2};
  for (int attempt = 0;
       attempt < 5 && !arp_ok && demo::device_threw.kind == io::testing::thrown::none; ++attempt) {
    lease out = pool.try_acquire();
    std::byte* f = out.append(60).data();
    std::memset(f, 0, 60);
    std::memset(f, 0xff, 6);
    std::memcpy(f + 6, me.bytes.data(), 6);
    put16(f + 12, 0x0806);
    put16(f + 14, 1);      // Ethernet
    put16(f + 16, 0x0800); // IPv4
    f[18] = std::byte{6};
    f[19] = std::byte{4};
    put16(f + 20, 1); // request
    std::memcpy(f + 22, me.bytes.data(), 6);
    std::memcpy(f + 28, my_ip, 4);
    std::memcpy(f + 38, gateway, 4);
    if (!demo::transmit("usb", e, std::move(out))) {
      platform::print("usb: ARP request not sent\n");
      co_return;
    }
    io::cancel_source src;
    exec::executor::deadline dl(ex, src, ex.now() + time::seconds(1));
    while (!arp_ok) {
      auto c = co_await demo::receive("usb", e, pool.try_acquire(), src.token());
      if (!c.status)
        break;
      const auto b = c.buffer.bytes();
      if (b.size() >= 42 && b[12] == std::byte{0x08} && b[13] == std::byte{0x06} &&
          b[21] == std::byte{2} && std::memcmp(b.data() + 28, gateway, 4) == 0) {
        if (!quiet)
          platform::print("usb: ARP reply from 10.0.2.2 at %02x:%02x:%02x:%02x:%02x:%02x\n",
                          std::to_integer<unsigned>(b[22]), std::to_integer<unsigned>(b[23]),
                          std::to_integer<unsigned>(b[24]), std::to_integer<unsigned>(b[25]),
                          std::to_integer<unsigned>(b[26]), std::to_integer<unsigned>(b[27]));
        arp_ok = true;
      }
    }
  }
}

#ifdef VTR_USB_DEMO_BENCH
// VTR_USB_DEMO_BENCH (rpi_zero_2w_bench): 200 ARP exchanges one after another, timed by
// the guest's counter: a frame out and one back through the controller, the function and
// QEMU's user network (TCG: a ceiling for the driver path, not a board's figure).
task<void> bench(ecm_t& e, exec::executor& ex) {
  constexpr int rounds = 200;
  int done = 0;
  const auto start = ex.now();
  while (done < rounds) {
    arp_ok = false;
    co_await arp(e, ex, true);
    if (!arp_ok)
      break;
    ++done;
  }
  const auto took = ex.now() - start;
  platform::print("usb bench: %d ARP exchanges, mean %lld us\n", done,
                  static_cast<long long>(took.ns / 1000 / (done > 0 ? done : 1)));
  arp_ok = done == rounds;
}
#endif

task<void> app(exec::executor& ex, exec::interrupt_source& irq) {
  io::cancel_source stop;
  exec::task_scope s(ex);
  s.spawn(service(irq, stop.token()));
  usb::device d;
  ecm_t e(hc, ex);
  auto spd = co_await usb::reset_root_port(hc, ex, {});
  lease scratch = pool.try_acquire();
  io::result<void> r = spd ? co_await usb::enumerate(hc, ex, *spd, 1, scratch, d, {})
                           : io::result<void>(std::unexpected(spd.error()));
#ifdef VTR_USB_DEMO_HUB
  // VTR_USB_DEMO_HUB (rpi_3b_bench): a hub on the root port, the function on its port 1.
  usb::device hub_dev = d;
  usb::hub_device<host_t, exec::executor, paged_buffer_pool<>> hub(hc, ex, pool);
  if (r)
    r = co_await hub.start(hub_dev, {});
  if (r) {
    platform::print("usb: hub %04x:%04x, %u ports\n", hub_dev.descriptor.vendor,
                    hub_dev.descriptor.product, hub.ports());
    auto port_speed = co_await hub.reset_port(1, {});
    r = port_speed ? co_await usb::enumerate(hc, ex, *port_speed, 2, scratch, d, {})
                   : io::result<void>(std::unexpected(port_speed.error()));
  }
#endif
  if (!r) {
    platform::print("usb: enumeration failed (%d)\n", static_cast<int>(r.error()));
  } else {
    describe(d);
    std::optional<usb::cdc::ecm_function> f;
    for (std::uint8_t i = 0; i < d.descriptor.configurations && !f; ++i)
      if (co_await usb::read_configuration(hc, ex, d, i, scratch, {}))
        f = usb::cdc::find_ecm(scratch.bytes());
    if (!f) {
      platform::print("usb: no CDC-ECM configuration\n");
    } else if (auto st = co_await e.start(d, *f, std::move(scratch), {}); !st) {
      platform::print("usb: ECM start failed (%d)\n", static_cast<int>(st.error()));
    } else {
      const auto m = e.mac();
      platform::print("usb: ECM configuration %u, MAC %02x:%02x:%02x:%02x:%02x:%02x, MTU %u\n",
                      f->configuration, m.bytes[0], m.bytes[1], m.bytes[2], m.bytes[3], m.bytes[4],
                      m.bytes[5], e.capabilities().mtu);
      if (co_await demo::ecm_catches_hold("usb", e, pool.try_acquire()))
        co_await arp(e, ex);
#ifdef VTR_USB_DEMO_BENCH
      if (arp_ok)
        co_await bench(e, ex);
#endif
    }
  }
  stop.request_cancel();
  co_await s.join();
}
#endif

std::optional<devicetree::node> node_of(const char* compatible) {
  std::optional<devicetree::node> found;
  platform::tree().each_compatible(compatible, [&](const devicetree::node& n) {
    found = n;
    return false;
  });
  return found;
}
} // namespace

int vtr::platform::app_main() noexcept {
  const auto& t = platform::tree();
  const auto n = node_of("brcm,bcm2708-usb");
  const auto reg = n ? t.cpu_reg(*n, 0) : std::nullopt;
  const auto spec = n ? t.interrupt(*n, 0) : std::nullopt;
  const auto bus_zero = n ? t.dma_address(*n, 0) : std::nullopt;
  if (!reg || !spec || !bus_zero || !platform::map_mmio(phys_addr{reg->address}, 0x1000)) {
    platform::print("usb: no DWC2 controller in the tree\n");
    return 1;
  }
  // The VideoCore bus sees the ARM's first GiB at dma-ranges' address (0xc0000000).
  dma_t dma(dma_t::window{phys_addr{0}, dma_addr{*bus_zero}, std::uint64_t{1} << 30});
  if (auto r = hc.init(bus(reg->address), dma); !r) {
    platform::print("usb: DWC2 init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  platform::print("usb: DWC2 host, %u channels, bus address of RAM 0x%llx\n", hc.channels(),
                  static_cast<unsigned long long>(*bus_zero));
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(*spec, usb_line)) {
    platform::print("usb: interrupt <%u %u> cannot be bound\n", spec->cells[0], spec->cells[1]);
    return 1;
  }
  platform::idle_source idle;
  exec::run(ex, app(ex, irq), idle, irq, hc);
  const auto& s = hc.stats();
  platform::print(
      "usb: %llu transfers, %llu stages, %llu stalls, %llu NAKs, %llu bounced, "
      "%llu canceled\n",
      static_cast<unsigned long long>(s.transfers), static_cast<unsigned long long>(s.stages),
      static_cast<unsigned long long>(s.stalls), static_cast<unsigned long long>(s.naks),
      static_cast<unsigned long long>(s.bounced), static_cast<unsigned long long>(s.cancels));
  hc.shutdown();
  if (!arp_ok || demo::device_threw.kind != io::testing::thrown::none)
    return 1;
  platform::print("usb demo ok\n");
  return 0;
}
