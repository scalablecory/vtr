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
// second over MDIO; a change sets the MAC's speed and duplex and reaches DHCP (which
// confirms the lease on return) and mDNS (which probes and announces again). A poll while
// the link is up is up to 8 MDIO frames (about 0.2 ms of busy-waiting on silicon); a PHY
// that stops answering is polled less and less often (phy::poll_backoff, up to 64 s), so a
// stuck port costs one bounded wait per interval, not one every second.
//
// Entropy: xlnx-zcu102's A53s have no FEAT_RNG and QEMU models no SoC RNG on it; the
// platform's board_entropy takes the firmware's /chosen/rng-seed. Our tree carries a
// placeholder there, which QEMU overwrites with random bytes when it loads the tree
// (qemu_fdt_randomize_seeds, at every reset); a board's bootloader must do the same, and
// a placeholder left as it is stops the composition (no working entropy source).
#include "app.hpp"
#include "native.hpp"
#include "report_net.hpp"

#include <vtr/cadence/gem.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/phy/phy.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/telemetry/counters.hpp>

using namespace vtr;

// Frames all fit the fixed blocks (as in uefi.cpp): the heap is margin.
const std::size_t vtr::platform::heap_bytes = 2u << 20;

namespace {
using bus = regs::mmio_bus<>;
using nic_type = cadence::gem_device<bus, platform::identity_dma>;
using mdio_type = cadence::gem_mdio<bus>;
using phy_type = phy::c22_phy<mdio_type>;
using dhcp_client = dhcp::client<net::udp_socket, exec::executor, notifying_dhcp_host>;

fixed_buffer_pool<16384, 40> conn_pool;
fixed_buffer_pool<4096, 40> resp_pool;
fixed_buffer_pool<2048, 16> mdns_pool;
fixed_buffer_pool<2048, 8> dhcp_pool;
fixed_buffer_pool<2048, 256> tx_pool;
fixed_buffer_pool<9216, native_limits.reassembly> reasm_pool;
// 256 posted to the device (one per receive descriptor), the rest for swaps.
fixed_buffer_pool<2048, 384> rx_pool;
alignas(64) std::byte tcp_memory[native_tcp_memory];
constexpr unsigned nic_line = 0;
constexpr std::uint16_t ring = 256;
// Keyed from the platform's entropy in app_main before anything draws from it.
random::generator root_rng(random::key{0, 0});
random::key new_key() noexcept { return random::key{root_rng.next(), root_rng.next()}; }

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
  const char* name() const { return "kernel-gem"; }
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
                                    {"rx_fragmented", n.rx_fragmented},
                                    {"rx_bad_length", n.rx_bad_length},
                                    {"rx_copied", n.rx_copied},
                                    {"rx_misaligned", n.rx_misaligned},
                                    {"dma_map_failures", n.dma_map_failures},
                                    {"rx_restarts", n.rx_restarts},
                                    {"tx_restarts", n.tx_restarts},
                                    {"tx_resets", n.tx_resets},
                                    {"tx_dropped", n.tx_dropped},
                                    {"rx_overruns", n.rx_overruns},
                                    {"bus_errors", n.bus_errors},
                                    {"interrupts", n.interrupts},
                                    {"link_changes", n.link_changes}};
    emit("gem", std::span<const telemetry::counter>(v));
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

// The PHY, polled once a second (see the file comment). A PHY that stops answering is
// reported once and polled less often (phy::poll_backoff): its link stays as it was last
// read.
task<void> watch_link(exec::executor& ex, phy_type& p, nic_type& nic, dhcp_client& dhcp,
                      web_app::app<env>& a, io::cancel_token stop) {
  bool failing = false;
  phy::poll_backoff every;
  while (co_await ex.sleep_for(time::seconds(every.interval), stop)) {
    const auto s = p.link_changed();
    if (!s) {
      if (!std::exchange(failing, true))
        platform::print("phy: no answer on MDIO\n");
      every.failed();
      continue;
    }
    if (std::exchange(failing, false))
      platform::print("phy: answering again\n");
    every.answered();
    if (!*s)
      continue;
    const phy::link_status& l = **s;
    (void)nic.set_link(l);
    if (l.up)
      platform::print("link up, %u Mb/s %s duplex\n", l.mbps, l.full_duplex ? "full" : "half");
    else
      platform::print("link down\n");
    dhcp.link_changed(l.up);
    a.responder.link_changed(l.up);
  }
}

task<void> main_task(exec::executor& ex, exec::interrupt_source& irq, net::stack& st, nic_type& nic,
                     phy_type& p, dhcp_client& dhcp, web_app::app<env>& a,
                     io::cancel_source& stop) {
  ex.spawn(net::receive_loop(st, nic, rx_pool, stop.token()));
  ex.spawn(service_nic(irq, nic, stop.token()));
  ex.spawn(dump_counters(ex, a, stop.token()));
  ex.spawn(watch_link(ex, p, nic, dhcp, a, stop.token()));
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
  exec::fixed_executor<web_app::executor_timers> ex{time::clock_ref(clock)};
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
  auto dma_mem = platform::memory().allocate(nic_type::memory_needed(ring, ring), 4096);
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
  const auto id = p.identify();
  if (!id || !p.start_autoneg()) {
    platform::print("gem: the PHY at %u does not answer\n", *phy_addr);
    return 1;
  }
  // The link as negotiation left it (at once on QEMU; a board's PHY takes seconds and the
  // first polls report it): the MAC's mode set before DHCP starts, which assumes a link.
  phy::link_status link{};
  if (const auto s = p.link_changed(); s && *s) {
    link = **s;
    (void)nic.set_link(link);
  }
  const auto mac = nic.mac();
  platform::print("gem %02x:%02x:%02x:%02x:%02x:%02x at 0x%llx, rings %u/%u, PHY %u id 0x%08x, "
                  "link %s %u Mb/s, at %lld ms since power-on\n",
                  mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4],
                  mac.bytes[5], static_cast<unsigned long long>(g.base), ring, ring, *phy_addr,
                  id->raw, link.up ? "up" : "down", link.mbps, ms(clock.now()));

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
  io::cancel_source stop;
  platform::idle_source idle;
  exec::run(ex, main_task(ex, irq, st, nic, p, dhcp, a, stop), idle, irq, nic, st);
  return 0;
}
