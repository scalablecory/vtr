// Composition root: the M1 web application on a Raspberry Pi kernel image (the
// aarch64-kernel platform, decision 0050), its network a USB CDC-ECM function on the
// BCM283x's DWC2 controller (decision 0070). The same silicon composed as two boards, one
// image each, chosen at compile time:
// - VTR_WEB_APP_BOARD_RPI_3B (platforms/rpi-3b): the USB port is behind a hub (the
//   LAN9514's on a Pi 3B; QEMU's usb-hub on raspi3b), so the image enumerates the hub
//   and brings up the first ECM function on its ports;
// - VTR_WEB_APP_BOARD_RPI_ZERO_2W (platforms/rpi-zero-2w): the OTG port as a host with
//   the function on it directly; the image holds no hub driver (its footprint gate
//   checks).
// With VTR_WEB_APP_NIC_LAN95XX the 3B's image uses its own Ethernet instead, the LAN9514's
// function on the hub's port 1 (hal/lan95xx; `web_app_rpi_3b_lan`), its address from the
// tree; QEMU has no LAN95xx, so that build is footprint-gated and twin-tested, not booted.
// Everything else is the board's tree: the controller's address and interrupt, and the
// bus address of RAM (dma-ranges) the controller's DMA goes through, non-coherent.
// After a USB loss (the function or the hub unplugged, a port disabled) the supervisor
// (vtr/usb/recovery.hpp) tears the ECM device down, waits for the function and brings it
// up again; DHCP and mDNS see the link go down and come back (review P13BU-11). The
// machine above the controller (pools, ECM, supervisor, stack, DHCP, the app, the link
// watch) is rpi_app.hpp and the USB path rpi_usb.hpp, which the simulated twin
// (sim/board_rpi.hpp) compiles too; this file holds the platform's part.
#include "rpi_app.hpp"

#include <optional>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/telemetry/counters.hpp>

using namespace vtr;

namespace {
using bus = regs::mmio_bus<>;
using dma_t = machine::linear_dma_domain<aarch64::noncoherent_memory>;
using host_t = dwc2::host<bus, dma_t>;
using web_app::rpi::board_name;

// The platform's frame allocator, beside the composition's groups.
struct platform_counters {
  template <class Emit>
  void operator()(Emit& emit) const {
    const auto fr = platform::default_frames();
    const telemetry::counter f[] = {{"allocated", fr.allocations},
                                    {"fallbacks", fr.fallbacks},
                                    telemetry::gauge("in_use", fr.in_use),
                                    {"largest", fr.largest}};
    emit("platform_frames", std::span<const telemetry::counter>(f));
  }
};
using composition = web_app::rpi::composition<host_t, platform_counters>;
using app_type = web_app::app<composition::env>;

alignas(64) std::byte tcp_memory[native_tcp_memory];
constexpr unsigned usb_line = 0;
random::generator root_rng(random::key{0, 0});

host_t hc;

void to_serial(void*, std::string_view s) noexcept { platform::write(s.data(), s.size()); }
long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }

task<void> dump_counters(exec::executor& ex, app_type& a, io::cancel_token stop) {
  while (co_await ex.sleep_for(time::seconds(30), stop)) {
    platform::print("vtr.dump\n");
    a.counters(web_app::report::to_sink{to_serial, nullptr});
    platform::print("vtr.uptime_ms %lld\n", ms(ex.now()));
  }
}

// The controller's interrupt: the driver services the core (poll), then the
// level-triggered line is unmasked again.
task<void> service_usb(exec::interrupt_source& irq, io::cancel_token stop) {
  for (;;) {
    auto r = co_await irq.wait(usb_line, stop);
    hc.poll();
    platform::rearm_irq(usb_line);
    if (!r)
      co_return;
  }
}

std::optional<devicetree::node> node_of(const char* compatible) {
  std::optional<devicetree::node> found;
  platform::tree().each_compatible(compatible, [&](const devicetree::node& n) {
    found = n;
    return false;
  });
  return found;
}

#if defined(VTR_WEB_APP_NIC_LAN95XX)
// The LAN9514's address: a board's chip has no EEPROM, and the firmware puts the address
// in the tree's node for the function (local-mac-address); without one, the chip's own.
std::optional<io::mac_address> tree_mac() {
  const auto n = node_of("usb424,ec00");
  const auto p = n ? n->find("local-mac-address") : std::nullopt;
  if (!p || p->value.size() != 6)
    return std::nullopt;
  io::mac_address m;
  for (std::size_t i = 0; i < 6; ++i)
    m.bytes[i] = std::to_integer<std::uint8_t>(p->value[i]);
  return m;
}
#endif

// The USB bring-up runs first, on its own: the stack needs the function's MAC address.
// The device connects some time after init powered the port: reset_root_port waits for it
// (root_connect_limit) and its debounce.
task<void> bring_up(exec::executor& ex, exec::interrupt_source& irq, composition& c,
                    io::cancel_token stop) {
  ex.spawn(service_usb(irq, stop));
#if defined(VTR_WEB_APP_NIC_LAN95XX)
  co_await c.bring_up(tree_mac());
#else
  co_await c.bring_up();
#endif
}

task<void> serve(exec::executor& ex, composition& c, io::cancel_token stop) {
  ex.spawn(dump_counters(ex, *c.a, stop));
  co_await c.serve(stop);
}

// The USB controller's power domain is the firmware's (the "USB HCD" power device): it is
// switched on through the property mailbox before the core is touched, as bare-metal
// stacks and Linux's raspberrypi-power domain do. A tree without the mailbox leaves it
// as the firmware set it (both boards' trees, and QEMU's, have one). QEMU answers the
// call; that the domain really comes up is checked on a board in phase 15.
constexpr std::uint32_t usb_power_device = 3;
alignas(16) std::uint32_t property_words[16];
bool power_usb() {
  const auto& b = platform::info().board;
  if (!b.mailbox) {
    platform::print("usb: no firmware mailbox; the USB power domain is left as it is\n");
    return true;
  }
  if (!platform::map_mmio(phys_addr{b.mailbox}, 0x40)) {
    platform::print("usb: the firmware mailbox cannot be mapped\n");
    return false;
  }
  bcm2835::firmware<bus, aarch64::noncoherent_memory> fw(bus(b.mailbox), property_words,
                                                         b.mailbox_dma_offset);
  const auto r = fw.set_power(usb_power_device, true);
  if (!r || (*r & 3) != 1) { // bit 0: on; bit 1: no such device
    platform::print("usb: the firmware did not power the USB domain (%d)\n",
                    r ? static_cast<int>(*r) : -1);
    return false;
  }
  platform::print("usb: power domain on\n");
  return true;
}
} // namespace

int vtr::platform::app_main() noexcept {
  platform::print_boot_timing();
  platform::entropy entropy;
  if (!random::seed_from(entropy, root_rng)) {
    platform::print("no working entropy source\n");
    return 1;
  }
  const auto& t = platform::tree();
  const auto n = node_of("brcm,bcm2708-usb");
  const auto reg = n ? t.cpu_reg(*n, 0) : std::nullopt;
  const auto spec = n ? t.interrupt(*n, 0) : std::nullopt;
  const auto bus_zero = n ? t.dma_address(*n, 0) : std::nullopt;
  if (!reg || !spec || !bus_zero || !platform::map_mmio(phys_addr{reg->address}, 0x1000)) {
    platform::print("usb: no DWC2 controller in the tree\n");
    return 1;
  }
  if (!power_usb())
    return 1;
  // The controller sees RAM through the tree's dma-ranges (the VideoCore bus: 0xc0000000).
  static dma_t dma(dma_t::window{phys_addr{0}, dma_addr{*bus_zero}, std::uint64_t{1} << 30});
  if (auto r = hc.init(bus(reg->address), dma); !r) {
    platform::print("usb: DWC2 init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  platform::clock clock;
  exec::fixed_executor<web_app::executor_timers> ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(*spec, usb_line)) {
    platform::print("usb: interrupt <%u %u> cannot be bound\n", spec->cells[0], spec->cells[1]);
    return 1;
  }
  platform::idle_source idle;
  static composition c(hc, ex, root_rng, &platform::print);
  io::cancel_source stop;
  exec::run(ex, bring_up(ex, irq, c, stop.token()), idle, irq, hc);
  if (!c.usb_up || !c.build_stack(time::clock_ref(clock), tcp_memory))
    return 1;
  exec::run(ex, serve(ex, c, stop.token()), idle, irq, hc, *c.st, c.link);
  return 0;
}
