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
// Everything else is the board's tree: the controller's address and interrupt, and the
// bus address of RAM (dma-ranges) the controller's DMA goes through, non-coherent.
#include "app.hpp"
#include "native.hpp"
#include "report_net.hpp"

#include <optional>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
#include <vtr/usb/hub.hpp>
#elif !defined(VTR_WEB_APP_BOARD_RPI_ZERO_2W)
#error "a Raspberry Pi image names its board: VTR_WEB_APP_BOARD_RPI_3B or _ZERO_2W"
#endif

using namespace vtr;

namespace {
using bus = regs::mmio_bus<>;
using dma_t = machine::linear_dma_domain<aarch64::noncoherent_memory>;
using host_t = dwc2::host<bus, dma_t>;
using nic_type = usb::cdc::ecm_device<host_t, exec::executor, 32>;
using dhcp_client = dhcp::client<net::udp_socket, exec::executor, notifying_dhcp_host>;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
constexpr const char* board_name = "rpi-3b";
#else
constexpr const char* board_name = "rpi-zero-2w";
#endif

fixed_buffer_pool<16384, 40> conn_pool;
fixed_buffer_pool<4096, 40> resp_pool;
fixed_buffer_pool<2048, 16> mdns_pool;
fixed_buffer_pool<2048, 8> dhcp_pool;
fixed_buffer_pool<2048, 64> tx_pool;
fixed_buffer_pool<9216, native_limits.reassembly> reasm_pool;
// One receive in flight on the bulk IN endpoint at a time (receive_loop), the rest for the
// stack's swaps; and the USB requests' scratch.
fixed_buffer_pool<2048, 32> rx_pool;
fixed_buffer_pool<2048, 4> usb_pool;
alignas(64) std::byte tcp_memory[native_tcp_memory];
constexpr unsigned usb_line = 0;
random::generator root_rng(random::key{0, 0});
random::key new_key() noexcept { return random::key{root_rng.next(), root_rng.next()}; }

host_t hc;

struct env {
  exec::executor& ex;
  net::stack& st;
  net::tcp_listener& listener;
  net::udp_socket& mdns;
  dhcp_client& dhcp;
  const nic_type& nic;
#ifdef VTR_WEB_APP_TEST_SERVICES
  net::tcp_listener& discard;
  net::tcp_listener& chargen;
  static constexpr bool stats_route = true;
  net::tcp_listener& discard_listener() { return discard; }
  net::tcp_listener& chargen_listener() { return chargen; }
#endif
  static constexpr bool address_events = true;
  void on_mdns_state(mdns::state s, const char* hostname) noexcept;

  exec::executor& timers() { return ex; }
  exec::executor& spawner() { return ex; }
  net::tcp_listener& http_listener() { return listener; }
  net::udp_socket& mdns_socket() { return mdns; }
  io::ipv4_address address() const noexcept { return st.interface().address; }
  bool on_link(io::ipv4_address a) const noexcept { return st.interface().on_link(a); }
  buffer_pool& conn_pool() { return ::conn_pool; }
  buffer_pool& resp_pool() { return ::resp_pool; }
  buffer_pool& mdns_pool() { return ::mdns_pool; }
  const char* name() const { return board_name; }
  const char* hostname() const { return "vtr"; }
  random::generator& rng() { return root_rng; }
  task<void> configure_network(io::cancel_token stop) { co_await dhcp.run(stop); }

  template <class Emit>
  void report_counters(Emit&& emit) const {
    web_app::report::stack(emit, st);
    web_app::report::dhcp(emit, dhcp.stats());
    const auto& n = nic.stats();
    const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                    {"tx_frames", n.tx_frames},
                                    {"tx_full", n.tx_full},
                                    {"tx_errors", n.tx_errors},
                                    {"rx_errors", n.rx_errors},
                                    {"rx_runts", n.rx_runts},
                                    {"rx_too_long", n.rx_too_long},
                                    {"link_changes", n.link_changes},
                                    {"notify_errors", n.notify_errors}};
    emit("ecm", std::span<const telemetry::counter>(v));
    const auto& u = hc.stats();
    const telemetry::counter w[] = {{"transfers", u.transfers},
                                    {"stages", u.stages},
                                    {"stalls", u.stalls},
                                    {"transaction_errors", u.transaction_errors},
                                    {"babble", u.babble},
                                    {"bounced", u.bounced},
                                    {"dma_map_failures", u.dma_map_failures},
                                    {"cancels", u.cancels},
                                    {"port_losses", u.port_losses}};
    emit("dwc2", std::span<const telemetry::counter>(w));
    web_app::report::executor(emit, ex);
    web_app::report::pool(emit, "pool.conn", ::conn_pool);
    web_app::report::pool(emit, "pool.resp", ::resp_pool);
    web_app::report::pool(emit, "pool.mdns", ::mdns_pool);
    web_app::report::pool(emit, "pool.dhcp", ::dhcp_pool);
    web_app::report::pool(emit, "pool.tx", ::tx_pool);
    web_app::report::pool(emit, "pool.rx", ::rx_pool);
    web_app::report::pool(emit, "pool.reasm", ::reasm_pool);
    const auto fr = platform::default_frames();
    const telemetry::counter f[] = {{"allocated", fr.allocations},
                                    {"fallbacks", fr.fallbacks},
                                    telemetry::gauge("in_use", fr.in_use),
                                    {"largest", fr.largest}};
    emit("platform_frames", std::span<const telemetry::counter>(f));
  }
};

void to_serial(void*, std::string_view s) noexcept { platform::write(s.data(), s.size()); }
long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }

void address_changed(void* ctx) noexcept {
  auto& a = *static_cast<web_app::app<env>*>(ctx);
  char text[16];
  text[io::format(a.env->address(), text)] = 0;
  platform::print("address %s at %lld ms since power-on\n", text, ms(a.env->ex.now()));
  a.address_changed();
}
bool reported_ready = false;
void env::on_mdns_state(mdns::state s, const char* hostname) noexcept {
  if (s != mdns::state::serving || std::exchange(reported_ready, true))
    return;
  platform::print("ready: %s.local serving HTTP at %lld ms since power-on\n", hostname,
                  ms(ex.now()));
}

task<void> dump_counters(exec::executor& ex, web_app::app<env>& a, io::cancel_token stop) {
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

// The function's link notifications (ECM's NETWORK_CONNECTION), read by nic.run, reach
// DHCP and mDNS as the virtio composition's link interrupts do. The ECM driver records
// them; this looks at the record at the notification period.
task<void> watch_link(exec::executor& ex, nic_type& nic, dhcp_client& dhcp, web_app::app<env>& a,
                      io::cancel_token stop) {
  while (co_await ex.sleep_for(time::milliseconds(250), stop)) {
    if (auto up = nic.link_changed()) {
      platform::print("link %s\n", *up ? "up" : "down");
      dhcp.link_changed(*up);
      a.responder.link_changed(*up);
    }
  }
}

// Finds the CDC-ECM function: on the root port (Zero 2 W), or on the first port of the hub
// there that has one (3B). `d` is the function's device; `f` its ECM interfaces.
struct usb_tree {
  usb::device root;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  usb::device function;
  usb::hub_device<host_t, exec::executor>* hub = nullptr;
#endif
  usb::device& ecm_device() noexcept {
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
    return function;
#else
    return root;
#endif
  }
};

task<io::result<usb::cdc::ecm_function>> find_function(exec::executor& ex, usb::device& d,
                                                       lease& scratch) {
  for (std::uint8_t i = 0; i < d.descriptor.configurations; ++i)
    if (co_await usb::read_configuration(hc, ex, d, i, scratch, {}))
      if (auto f = usb::cdc::find_ecm(scratch.bytes()))
        co_return *f;
  co_return std::unexpected(io::error::unsupported);
}

task<io::result<usb::cdc::ecm_function>> bring_up_usb(exec::executor& ex, usb_tree& t,
                                                      lease& scratch) {
  // The device connects some time after init powered the port: reset_root_port waits for
  // it (root_connect_limit) and its debounce.
  auto spd = co_await usb::reset_root_port(hc, ex, {});
  if (!spd)
    co_return std::unexpected(spd.error());
  if (auto r = co_await usb::enumerate(hc, ex, *spd, 1, scratch, t.root, {}); !r)
    co_return std::unexpected(r.error());
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  if (auto r = co_await t.hub->start(t.root, usb_pool.try_acquire(), {}); !r) {
    platform::print("usb: the device on the root port is not a working hub (%d)\n",
                    static_cast<int>(r.error()));
    co_return std::unexpected(r.error());
  }
  platform::print("usb: hub %04x:%04x, %u ports\n", t.root.descriptor.vendor,
                  t.root.descriptor.product, t.hub->ports());
  for (std::uint8_t p = 1; p <= t.hub->ports(); ++p) {
    // Address 1 is the hub; a device on port p gets 1 + p (at most 16), so one left
    // addressed on an earlier port (not ECM) never shares an address with the next, and
    // one that failed enumeration is left behind a disabled port (enumerate_port).
    const auto address = static_cast<std::uint8_t>(1 + p);
    if (!co_await t.hub->enumerate_port(p, address, scratch, t.function, {}))
      continue;
    if (auto f = co_await find_function(ex, t.function, scratch)) {
      platform::print("usb: CDC-ECM on hub port %u\n", p);
      co_return *f;
    }
  }
  co_return std::unexpected(io::error::not_connected);
#else
  co_return co_await find_function(ex, t.root, scratch);
#endif
}

// The USB devices live as long as the image (the function's pipes point into them).
usb_tree tree;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
usb::hub_device<host_t, exec::executor>* hub_of(exec::executor& ex) {
  static usb::hub_device<host_t, exec::executor> hub(hc, ex);
  return &hub;
}
#endif

// The USB bring-up runs first, on its own: the stack needs the function's MAC address.
bool usb_up = false;
task<void> bring_up(exec::executor& ex, exec::interrupt_source& irq, nic_type& nic,
                    io::cancel_token stop) {
  ex.spawn(service_usb(irq, stop));
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  tree.hub = hub_of(ex);
#endif
  lease scratch = usb_pool.try_acquire();
  auto f = co_await bring_up_usb(ex, tree, scratch);
  if (!f) {
    platform::print("usb: no CDC-ECM function (%d)\n", static_cast<int>(f.error()));
    co_return;
  }
  if (auto r = co_await nic.start(tree.ecm_device(), *f, std::move(scratch), {}); !r) {
    platform::print("usb: ECM start failed (%d)\n", static_cast<int>(r.error()));
    co_return;
  }
  usb_up = true;
}

task<void> serve(exec::executor& ex, net::stack& st, nic_type& nic, dhcp_client& dhcp,
                 web_app::app<env>& a, io::cancel_source& stop) {
  ex.spawn(net::receive_loop(st, nic, rx_pool, stop.token()));
  ex.spawn(nic.run(stop.token()));
  ex.spawn(watch_link(ex, nic, dhcp, a, stop.token()));
  ex.spawn(dump_counters(ex, a, stop.token()));
  co_await a.run(stop.token());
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
  static nic_type nic(hc, ex);
  io::cancel_source stop;
  exec::run(ex, bring_up(ex, irq, nic, stop.token()), idle, irq, hc);
  if (!usb_up)
    return 1;
  const auto mac = nic.mac();
  platform::print("%s: CDC-ECM %02x:%02x:%02x:%02x:%02x:%02x over DWC2, MTU %u, at %lld ms since "
                  "power-on\n",
                  board_name, mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4],
                  mac.bytes[5], nic.capabilities().mtu, ms(clock.now()));

  net::stack_config scfg{.secret = new_key()};
  scfg.mac = mac;
  apply_native_buffers(scfg);
  static native_stack st(scfg, time::clock_ref(clock), tx_pool, tcp_memory);
  net::attach_device(st, nic);
  st.enable_reassembly(reasm_pool);
  auto listener = st.tcp_listen(80);
  auto mdns_sock = st.udp_bind(mdns::port);
  auto dhcp_sock = st.udp_bind(dhcp::client_port);
  if (!listener || !mdns_sock || !dhcp_sock)
    return 1;
#ifdef VTR_WEB_APP_TEST_SERVICES
  auto discard = st.tcp_listen(9);
  auto chargen = st.tcp_listen(19);
  if (!discard || !chargen)
    return 1;
#endif
  st.join_group(mdns::group);
  notifying_dhcp_host host(st);
  dhcp::config dc{.seed = new_key()};
  dc.hostname = "vtr";
  static dhcp_client dhcp(*dhcp_sock, ex, host, mac, dhcp_pool, dc);
  net::report_address_loss(st, dhcp);
#ifdef VTR_WEB_APP_TEST_SERVICES
  static env e{ex, st, *listener, *mdns_sock, dhcp, nic, *discard, *chargen};
#else
  static env e{ex, st, *listener, *mdns_sock, dhcp, nic};
#endif
  static web_app::app<env> a(e);
  host.on_change(&address_changed, &a);
  exec::run(ex, serve(ex, st, nic, dhcp, a, stop), idle, irq, hc, st);
  return 0;
}
