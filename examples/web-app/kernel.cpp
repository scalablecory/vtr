// Composition root: the arm64 kernel image (platforms/aarch64-kernel) on a board with a
// Cadence GEM, QEMU's xlnx-zcu102 (phase 13b, decision 0066). The platform hands over the
// machine and the device tree; this file takes the first GEM the tree enables
// (board::find_gem: status, phy-handle, pclk), binds its interrupt (a GIC-400 SPI, level)
// to the executor's interrupt source, sets its MDIO clock from the pclk, takes the PHY its
// phy-handle names (or the first one found on the port without one), and runs the native
// stack, DHCP client and the same app as the other compositions. Diagnostics go to the
// serial console.
//
// The link: QEMU's GEM raises no interrupt when its PHY's link changes (and a board's PHY
// interrupt is wired to a GPIO this platform does not drive), so the PHY is polled once a
// second over MDIO by an event source of the run loop (gem_link.hpp's link_watch, which the
// simulated twin runs too); a change sets the MAC's speed and duplex and reaches DHCP
// (which confirms the lease on return) and mDNS (which probes and announces again). A PHY
// that stops answering is polled less and less often (phy::poll_backoff, up to 64 s).
//
// Entropy: xlnx-zcu102's A53s have no FEAT_RNG and QEMU models no SoC RNG on it; the
// platform's board_entropy takes the firmware's /chosen/rng-seed. Our tree carries a
// placeholder there, which QEMU overwrites with random bytes when it loads the tree
// (qemu_fdt_randomize_seeds, at every reset); a board's bootloader must do the same, and
// a placeholder left as it is stops the composition (no working entropy source).
#include "app.hpp"
#include "gem_link.hpp"
#include "native.hpp"
#include "report_net.hpp"

#include <string_view>
#include <vtr/allocators/pages.hpp>
#include <vtr/cadence/gem.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/phy/phy.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/telemetry/counters.hpp>

using namespace vtr;

namespace {
using bus = regs::mmio_bus<>;
using nic_type = cadence::gem_device<bus, platform::identity_dma>;
using mdio_type = cadence::gem_mdio<bus>;
using phy_type = phy::c22_phy<mdio_type>;
using dhcp_client = dhcp::client<net::legacy::udp_socket, exec::executor, notifying_dhcp_host>;

// The pools take slabs from the system pages as they are used and give them back with one
// spare (decision 0113 item 7); the counts that bound them are the stack's and the server's
// limits, not the pools'.
paged_buffer_pool<> conn_pool{16384};
paged_buffer_pool<> resp_pool{4096};
paged_buffer_pool<> mdns_pool{2048};
paged_buffer_pool<> dhcp_pool{2048};
paged_buffer_pool<> tx_pool{2048};
paged_buffer_pool<> reasm_pool{9216};
// 256 posted to the device (one per receive descriptor), more for swaps.
paged_buffer_pool<> rx_pool{2048};
net::tcp_buffer_pools<> tcp_buffers{native_tcp_rx, native_tcp_tx};
constexpr unsigned nic_line = 0;
constexpr std::uint16_t ring = 256;
// Keyed from the platform's entropy in app_main before anything draws from it.
random::generator root_rng(random::key{0, 0});
random::key new_key() noexcept { return random::key{root_rng.next(), root_rng.next()}; }

struct env {
  exec::executor& ex;
  net::stack& st;
  net::legacy::tcp_listener& listener;
  net::legacy::udp_socket& mdns;
  dhcp_client& dhcp;
  const nic_type& nic;
#ifdef VTR_WEB_APP_TEST_SERVICES
  net::legacy::tcp_listener& discard;
  net::legacy::tcp_listener& chargen;
  static constexpr bool stats_route = true;
  net::legacy::tcp_listener& discard_listener() { return discard; }
  net::legacy::tcp_listener& chargen_listener() { return chargen; }
#endif

  static constexpr bool address_events = true;
  void on_mdns_state(mdns::state s, const char* hostname) noexcept;

  exec::executor& timers() { return ex; }
  exec::executor& spawner() { return ex; }
  net::legacy::tcp_listener& http_listener() { return listener; }
  net::legacy::udp_socket& mdns_socket() { return mdns; }
  io::ipv4_address address() const noexcept { return st.interface().address; }
  bool on_link(io::ipv4_address a) const noexcept { return st.interface().on_link(a); }
  buffer_pool& conn_pool() { return ::conn_pool; }
  buffer_pool& resp_pool() { return ::resp_pool; }
  buffer_pool& mdns_pool() { return ::mdns_pool; }
  const char* name() const { return "kernel-gem"; }
  const char* hostname() const { return "vtr"; }
  random::generator& rng() { return root_rng; }
  task<void> configure_network(io::cancel_token stop) { co_await dhcp.run(stop); }

  template <class Emit>
  void report_counters(Emit&& emit) const;
};

using watch_type = web_app::gem::link_watch<phy_type, nic_type, dhcp_client, web_app::app<env>>;
const watch_type* link_watch = nullptr; // for the counters

template <class Emit>
void env::report_counters(Emit&& emit) const {
  web_app::report::stack(emit, st);
  web_app::report::dhcp(emit, dhcp.stats());
  web_app::gem::report_gem(emit, nic);
  if (link_watch != nullptr)
    web_app::gem::report_phy(emit, *link_watch);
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

void to_serial(void*, std::string_view s) noexcept { platform::write(s.data(), s.size()); }

long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }

void address_changed(void* ctx) noexcept {
  auto& a = *static_cast<web_app::app<env>*>(ctx);
  char text[16];
  text[io::format(a.env->address(), text)] = 0;
  platform::print("address %s at %lld ms since power-on\n", text, ms(a.env->ex.now()));
  a.address_changed();
}
// The name the last ready line gave (empty before the first), the responder's label size:
// a ready line at the first serving state, and a fresh one after a conflict's rename.
char ready_name[64] = {};
void env::on_mdns_state(mdns::state s, const char* hostname) noexcept {
  const std::string_view name(hostname);
  if (s != mdns::state::serving || name == std::string_view(ready_name))
    return;
  ready_name[name.copy(ready_name, sizeof ready_name - 1)] = 0;
  platform::print("ready: %s.local serving HTTP at %lld ms since power-on\n", hostname,
                  ms(ex.now()));
}

// Every library's counters every 30 s (report.hpp).
struct dump {
  exec::executor* ex;
  web_app::app<env>* a;
  void operator()() const {
    platform::print("vtr.dump\n");
    a->counters(web_app::report::to_sink{to_serial, nullptr});
    platform::print("vtr.uptime_ms %lld\n", ms(ex->now()));
  }
};
task<void> dump_counters(exec::executor& ex, web_app::app<env>& a, io::cancel_token stop) {
  co_await web_app::report::every(ex, time::seconds(30), dump{&ex, &a}, stop);
}

// The GEM's line (level): read and clear its causes (acknowledge clears them the way the
// GEM was built to: by the read, or by writing them back), then unmask the line. The
// receive and transmit work (transmitted leases reclaimed on the transmit-complete
// interrupt) happens in the driver's poll(), which the loop runs after every wake.
task<void> service_nic(exec::interrupt_source& irq, nic_type& nic, io::cancel_token stop) {
  while (co_await irq.wait(nic_line, stop)) {
    (void)nic.acknowledge();
    platform::rearm_irq(nic_line);
  }
}

task<void> main_task(exec::executor& ex, exec::interrupt_source& irq, net::stack& st, nic_type& nic,
                     web_app::app<env>& a, io::cancel_source& stop) {
  ex.spawn(net::receive_loop(st, nic, rx_pool, stop.token()));
  ex.spawn(service_nic(irq, nic, stop.token()));
  ex.spawn(dump_counters(ex, a, stop.token()));
  co_await a.run(stop.token());
}
} // namespace

int vtr::platform::app_main() noexcept {
  platform::print_boot_timing();
  platform::entropy entropy;
  if (!random::seed_from(entropy, root_rng)) {
    platform::print("no working entropy source (FEAT_RNG, an RNG, /chosen/rng-seed)\n");
    return 1;
  }
  platform::print("entropy: %s\n", platform::entropy_name());
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);

  const auto found = platform::board::find_gem(platform::tree());
  if (!found || !found->irq || !platform::map_mmio(phys_addr{found->base}, 0x1000)) {
    platform::print("no usable Cadence GEM in the tree\n");
    return 1;
  }
  const platform::board::gem_node& g = *found;
  if (g.phy == -2 || g.pclk_hz > 0xffffffffu) {
    platform::print("gem: its phy-handle or pclk in the tree is unusable\n");
    return 1;
  }
  if (!platform::bind_irq(*g.irq, nic_line)) {
    platform::print("gem: interrupt <%u %u> cannot be bound\n", g.irq->cells[0], g.irq->cells[1]);
    return 1;
  }
  auto dma_mem = alloc::pages_provider::allocate(nic_type::memory_needed(ring, ring), 4096);
  if (!dma_mem)
    return 1;
  platform::identity_dma dma;
  static nic_type nic;
  cadence::gem_config nc;
  nc.rx_ring = ring;
  nc.tx_ring = ring;
  nc.pclk_hz = static_cast<std::uint32_t>(g.pclk_hz);
  if (auto r = nic.init(bus(g.base), dma, *dma_mem, rx_pool, nc); !r) {
    platform::print("gem: init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  static mdio_type mdio = nic.mdio();
  // The PHY the tree names (on a shared MDIO bus the first one found may be another
  // MAC's); without a phy-handle, the first one on the port.
  const auto phy_addr =
      g.phy >= 0 ? std::expected<std::uint8_t, phy::error>(static_cast<std::uint8_t>(g.phy))
                 : phy::find_c22(mdio);
  if (!phy_addr) {
    platform::print("gem: no PHY on the MDIO port\n");
    return 1;
  }
  static phy_type p(mdio, *phy_addr);
  const auto started = web_app::gem::start_phy(p, nic);
  if (!started) {
    platform::print("gem: the PHY at %u does not answer\n", *phy_addr);
    return 1;
  }
  const phy::link_status link = started->link;
  const auto mac = nic.mac();
  platform::print("gem %02x:%02x:%02x:%02x:%02x:%02x at 0x%llx, rings %u/%u, PHY %u id 0x%08x, "
                  "link %s %u Mb/s, at %lld ms since power-on\n",
                  mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4],
                  mac.bytes[5], static_cast<unsigned long long>(g.base), ring, ring, *phy_addr,
                  started->id.raw, link.up ? "up" : "down", link.mbps, ms(clock.now()));

  net::stack_config scfg{.secret = new_key()};
  scfg.mac = mac;
  apply_native_config(scfg);
  static native_stack st(scfg, native_limits, time::clock_ref(clock), tx_pool, tcp_buffers.pools());
  net::attach_device(st, nic);
  st.enable_reassembly(reasm_pool);
  auto listener = net::legacy::tcp_listen(st, 80);
  auto mdns_sock = net::legacy::udp_bind(st, mdns::port);
  auto dhcp_sock = net::legacy::udp_bind(st, dhcp::client_port);
  if (!listener || !mdns_sock || !dhcp_sock)
    return 1;
#ifdef VTR_WEB_APP_TEST_SERVICES
  auto discard = net::legacy::tcp_listen(st, 9);
  auto chargen = net::legacy::tcp_listen(st, 19);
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
  static watch_type watch(ex, p, nic, dhcp, a, &platform::print);
  link_watch = &watch;
  io::cancel_source stop;
  platform::idle_source idle;
  exec::run(ex, main_task(ex, irq, st, nic, a, stop), idle, irq, nic, st, watch);
  return 0;
}
