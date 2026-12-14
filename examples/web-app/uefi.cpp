// Composition root: bootable UEFI image, x86-64 (x86_64-uefi) or AArch64 (aarch64-uefi),
// through the platforms' arch-neutral names (decision 0036). The platform hands over the machine;
// this file finds the NIC on PCI, wires its MSI-X interrupts to the executor's interrupt
// source, and runs the native stack, DHCP client and the same app as the Linux
// compositions. Diagnostics go to the serial console.
//
// The NIC is chosen at compile time (decision 0060), one image each: virtio-net by
// default, the Intel 82574L with VTR_WEB_APP_NIC_E1000E, the 82576 with VTR_WEB_APP_NIC_IGB.
// An image holds the code of its NIC's driver alone (the footprint gates check it).
//
// The TLS images (VTR_WEB_APP_TLS) also serve HTTPS on port 443 (https.hpp). Their
// credentials are compiled in from the header VTR_WEB_APP_TLS_CREDENTIALS names (no
// default: without it the image does not compile); the DRBG is instantiated from
// RDSEED/RDRAND (RNDR on AArch64). The test image (web_app_uefi_tls_test,
// VTR_WEB_APP_TLS_TEST) has the test credentials and /stats; a shipped one
// (web_app_uefi_tls) refuses the test credentials at compile time (credentials_check.hpp)
// and serves no /stats; it takes throwaway credentials only when the build asked for them
// (VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS, credentials.cmake), and says so at boot.
#include "app.hpp"
#include "native.hpp"
#include "report_net.hpp"
#ifdef VTR_WEB_APP_TLS
#ifndef VTR_WEB_APP_TLS_CREDENTIALS
#error "a TLS image names its credentials header with VTR_WEB_APP_TLS_CREDENTIALS (no default)"
#endif
#include "https.hpp"
#include VTR_WEB_APP_TLS_CREDENTIALS

#include "credentials_check.hpp"
#endif

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/telemetry/counters.hpp>
#if defined(VTR_WEB_APP_NIC_E1000E) || defined(VTR_WEB_APP_NIC_IGB)
#define VTR_WEB_APP_NIC_INTEL 1
#include <vtr/e1000/pci.hpp>
#include <vtr/regs/regs.hpp>
#ifdef VTR_WEB_APP_NIC_E1000E
#include <vtr/e1000/e1000e.hpp>
#else
#include <vtr/e1000/igb.hpp>
#endif
#else
#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>
#endif

using namespace vtr;

// The platform heap only backs coroutine frames that fit no fixed block, which this
// composition's frames all do (frames.fallbacks stays 0 under the interop and soak loads):
// 2 MiB is margin, not need. The rest of RAM stays with platform::memory().
const std::size_t vtr::platform::heap_bytes = 2u << 20;

namespace {
#if defined(VTR_WEB_APP_NIC_E1000E)
using nic_type = e1000::e1000e_device<regs::mmio_bus<>, platform::identity_dma>;
constexpr std::uint16_t nic_device_id = e1000::device_82574l;
constexpr const char* nic_name = "e1000e";
#elif defined(VTR_WEB_APP_NIC_IGB)
using nic_type = e1000::igb_device<regs::mmio_bus<>, platform::identity_dma>;
constexpr std::uint16_t nic_device_id = e1000::device_82576;
constexpr const char* nic_name = "igb";
#else
using nic_type = virtio::net_device<virtio::pci_transport, platform::identity_dma>;
constexpr const char* nic_name = "virtio";
#endif
using dhcp_client = dhcp::client<net::legacy::udp_socket, exec::executor, notifying_dhcp_host>;

fixed_buffer_pool<16384, 40> conn_pool;
fixed_buffer_pool<4096, 40> resp_pool;
fixed_buffer_pool<2048, 16> mdns_pool;
fixed_buffer_pool<2048, 8> dhcp_pool;
fixed_buffer_pool<2048, 256> tx_pool;
fixed_buffer_pool<9216, native_limits.reassembly> reasm_pool;
// 256 posted to the device (one per descriptor with MRG_RXBUF), the rest for swaps.
fixed_buffer_pool<2048, 384> rx_pool;
alignas(64) std::byte tcp_memory[native_tcp_memory];
#if defined(VTR_WEB_APP_TEST_SERVICES) && !defined(VTR_WEB_APP_NIC_INTEL)
// The bulk services' frames for segmentation offload (HOST_TSO4/6): up to 64 KiB of
// segments each, cut by the device. Only the test image, which serves bulk data, pays.
fixed_buffer_pool<65536, 8> tso_pool;
#endif
constexpr unsigned nic_line = 0;
constexpr unsigned link_line = 1; // virtio config changes (link state)
// Keyed from RDSEED/RDRAND in app_main before anything draws from it.
random::generator root_rng(random::key{0, 0});
random::key new_key() noexcept { return random::key{root_rng.next(), root_rng.next()}; }
#ifdef VTR_WEB_APP_TLS
// The image has no wall clock. The TLS server issues no tickets, so it reads this for
// nothing a client sees; milliseconds since power-on stand in.
struct uptime_clock {
  exec::executor* ex;
  std::uint64_t unix_ms() const noexcept {
    return static_cast<std::uint64_t>(ex->now().ns / 1'000'000);
  }
};
#endif

struct env {
  exec::executor& ex;
  net::stack& st;
  net::legacy::tcp_listener& listener;
  net::legacy::udp_socket& mdns;
  dhcp_client& dhcp;
  const nic_type& nic;
#ifdef VTR_WEB_APP_TEST_SERVICES
  // The test image (web_app_uefi_test) also serves TCP discard, chargen and /stats.
  net::legacy::tcp_listener& discard;
  net::legacy::tcp_listener& chargen;
  static constexpr bool stats_route = true;
  net::legacy::tcp_listener& discard_listener() { return discard; }
  net::legacy::tcp_listener& chargen_listener() { return chargen; }
#endif
#ifdef VTR_WEB_APP_TLS
#ifdef VTR_WEB_APP_TLS_TEST
  // The TLS test image serves /stats (its tests read the https and frame counters there);
  // no TLS image serves the bulk services.
  static constexpr bool stats_route = true;
#endif
  web_app::https_server<net::legacy::tcp_listener>& tls;
  net::legacy::tcp_listener& secure;
  web_app::https_server<net::legacy::tcp_listener>& https() { return tls; }
  net::legacy::tcp_listener& https_listener() { return secure; }
#endif

  // Address changes come from the DHCP host's hook (address_changed below), so neither the
  // responder nor the console polls for them; readiness comes from the responder.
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
  const char* name() const {
#if defined(VTR_WEB_APP_NIC_E1000E)
    return "uefi-e1000e";
#elif defined(VTR_WEB_APP_NIC_IGB)
    return "uefi-igb";
#else
    return "uefi-virtio";
#endif
  }
  const char* hostname() const { return "vtr"; }
  random::generator& rng() { return root_rng; }
  task<void> configure_network(io::cancel_token stop) { co_await dhcp.run(stop); }

  template <class Emit>
  void report_counters(Emit&& emit) const {
    web_app::report::stack(emit, st);
    web_app::report::dhcp(emit, dhcp.stats());
    const auto& n = nic.stats();
#ifdef VTR_WEB_APP_NIC_INTEL
    const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                    {"tx_frames", n.tx_frames},
                                    {"tx_full", n.tx_full},
                                    {"rx_errors", n.rx_errors},
                                    {"rx_fragmented", n.rx_fragmented},
                                    {"rx_bad_length", n.rx_bad_length},
                                    {"rx_copied", n.rx_copied},
                                    {"dma_map_failures", n.dma_map_failures},
                                    {"interrupt_rearms", n.interrupt_rearms},
                                    {"link_changes", n.link_changes}};
#else
    const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                    {"tx_frames", n.tx_frames},
                                    {"tx_full", n.tx_full},
                                    {"rx_short", n.rx_short},
                                    {"bad_used", n.bad_used},
                                    {"notifications", n.notifications},
                                    {"tx_csum_offloaded", n.tx_csum_offloaded},
                                    {"tx_segmented", n.tx_segmented},
                                    {"rx_csum_valid", n.rx_csum_valid},
                                    {"link_changes", n.link_changes},
                                    {"needs_reset", n.needs_reset}};
#endif
    emit(nic_name, std::span<const telemetry::counter>(v));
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

// Boot-to-ready milestones on the serial console, as they happen: the address from the
// DHCP host's hook, readiness from the responder's observer.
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
#ifdef VTR_WEB_APP_TLS
  platform::print("ready: %s.local serving HTTP and HTTPS at %lld ms since power-on\n", hostname,
                  ms(ex.now()));
#else
  platform::print("ready: %s.local serving HTTP at %lld ms since power-on\n", hostname,
                  ms(ex.now()));
#endif
}

// Every library's counters every 30 s (the soak test compares the resource gauges among
// them between quiet points: examples/web-app/tests/soak_test.py). The only timer of the
// composition itself: an idle image otherwise wakes only for protocol timers
// (report.hpp's every()).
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

// Link-state changes arrive as config-change interrupts; carrier loss and return reach DHCP
// (which confirms the lease on return) and mDNS (which probes and announces again).
task<void> watch_link(exec::interrupt_source& irq, nic_type& nic, dhcp_client& dhcp,
                      web_app::app<env>& a, io::cancel_token stop) {
  while (!stop.requested()) {
    if (!co_await irq.wait(link_line, stop))
      co_return;
    if (auto up = nic.link_changed()) {
      platform::print("link %s\n", *up ? "up" : "down");
      dhcp.link_changed(*up);
      a.responder.link_changed(*up);
    }
  }
}

bool link_irq = false;

task<void> main_task(exec::executor& ex, exec::interrupt_source& irq, net::stack& st, nic_type& nic,
                     dhcp_client& dhcp, web_app::app<env>& a, io::cancel_source& stop) {
  ex.spawn(net::receive_loop(st, nic, rx_pool, stop.token()));
  ex.spawn(dump_counters(ex, a, stop.token()));
  if (link_irq)
    ex.spawn(watch_link(irq, nic, dhcp, a, stop.token()));
  co_await a.run(stop.token());
}

struct found_device {
  bool found = false;
  pci::address addr{};
};
} // namespace

int vtr::platform::app_main() noexcept {
  platform::print_boot_timing();
  platform::entropy entropy;
  if (!random::seed_from(entropy, root_rng)) {
    platform::print("no working entropy source (RDSEED/RDRAND, RNDR)\n");
    return 1;
  }
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  // The machine services through their HAL concepts (decision 0025).
  platform::interrupt_lines lines;
  lines.set_sink(&irq);

  platform::config_access cfg = platform::pci_config();
  found_device nicdev;
  pci::enumerate(cfg, [&](pci::device<platform::config_access>& d) {
#ifdef VTR_WEB_APP_NIC_INTEL
    if (!nicdev.found && d.vendor() == e1000::pci_vendor_intel && d.device_id() == nic_device_id)
      nicdev = {true, d.addr()};
#else
    if (!nicdev.found && d.vendor() == virtio::pci_vendor &&
        (d.device_id() == virtio::pci_device_net_modern ||
         d.device_id() == virtio::pci_device_net_transitional)) {
      nicdev = {true, d.addr()};
    }
#endif
  });
  if (!nicdev.found) {
    platform::print("no %s device\n", nic_name);
    return 1;
  }
  pci::device<platform::config_access> pdev(cfg, nicdev.addr);
#ifdef VTR_WEB_APP_NIC_INTEL
  e1000::pci_function fn;
  if (!fn.probe(pdev, platform::pci_bridge(), platform::mmio{})) {
    platform::print("%s: BAR0 not usable\n", nic_name);
    return 1;
  }
  if (!fn.set_msix(0, lines.message_for(nic_line))) {
    platform::print("%s: no MSI-X\n", nic_name);
    return 1;
  }
  constexpr std::uint16_t ring = 256;
  auto dma_mem = platform::memory().allocate(nic_type::memory_needed(ring, ring), 4096);
  if (!dma_mem)
    return 1;
  platform::identity_dma dma;
  static nic_type nic;
  e1000::nic_config nc;
  nc.rx_ring = ring;
  nc.tx_ring = ring;
  nc.rx_vector = 0;
  link_irq = fn.set_msix(1, lines.message_for(link_line));
  if (link_irq)
    nc.link_vector = 1;
  if (auto r = nic.init(regs::mmio_bus<>(fn.registers()), dma, *dma_mem, rx_pool, nc); !r) {
    platform::print("%s: init failed (%d)\n", nic_name, static_cast<int>(r.error()));
    return 1;
  }
  const auto mac = nic.mac();
  platform::print("%s %02x:%02x:%02x:%02x:%02x:%02x, rings %u/%u, link %s, at %lld ms since "
                  "power-on\n",
                  nic_name, mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4],
                  mac.bytes[5], nic.rx_ring_size(), nic.tx_ring_size(),
                  nic.link_up() ? "up" : "down", ms(clock.now()));
#else
  virtio::pci_transport transport;
  if (!transport.probe(pdev, platform::pci_bridge(), platform::mmio{})) {
    platform::print("virtio-net: no modern interface\n");
    return 1;
  }
  if (!transport.set_msix(0, lines.message_for(nic_line))) {
    platform::print("virtio-net: no MSI-X\n");
    return 1;
  }
  auto dma_mem = platform::memory().allocate(nic_type::memory_needed(256), 4096);
  if (!dma_mem)
    return 1;
  platform::identity_dma dma;
  static nic_type nic;
  virtio::net_config nc;
  nc.rx_vector = 0;
  link_irq = transport.set_msix(1, lines.message_for(link_line));
  if (link_irq)
    nc.config_vector = 1;
  if (auto r = nic.init(transport, dma, *dma_mem, rx_pool, nc); !r) {
    platform::print("virtio-net: init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  const auto mac = nic.mac();
  platform::print("virtio-net %02x:%02x:%02x:%02x:%02x:%02x, queue %u, features %llx, link %s, "
                  "at %lld ms since power-on\n",
                  mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4],
                  mac.bytes[5], nic.queue_size(), static_cast<unsigned long long>(nic.features()),
                  nic.link_up() ? "up" : "down", ms(clock.now()));
#endif

  net::stack_config scfg{.secret = new_key()};
  scfg.mac = mac;
  apply_native_config(scfg);
  static native_stack st(scfg, time::clock_ref(clock), tx_pool, tcp_memory);
  net::attach_device(st, nic);
  st.enable_reassembly(reasm_pool);
  auto listener = net::legacy::tcp_listen(st, 80);
  auto mdns_sock = net::legacy::udp_bind(st, mdns::port);
  auto dhcp_sock = net::legacy::udp_bind(st, dhcp::client_port);
  if (!listener || !mdns_sock || !dhcp_sock)
    return 1;
#ifdef VTR_WEB_APP_TEST_SERVICES
  auto discard = net::legacy::tcp_listen(st, 9);  // TCP discard (RFC 863)
  auto chargen = net::legacy::tcp_listen(st, 19); // TCP chargen (RFC 864)
  if (!discard || !chargen)
    return 1;
#ifndef VTR_WEB_APP_NIC_INTEL
  st.use_segmentation(tso_pool); // used when the device negotiated segmentation
#endif
#endif
  st.join_group(mdns::group);
  notifying_dhcp_host host(st);
  dhcp::config dc{.seed = new_key()};
  dc.hostname = "vtr";
  static dhcp_client dhcp(*dhcp_sock, ex, host, mac, dhcp_pool, dc);
  net::report_address_loss(st, dhcp);
#ifdef VTR_WEB_APP_TLS
  // The DRBG refers to the entropy source for its reseeds: both live as long as the image.
  static platform::entropy tls_entropy;
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(tls_entropy)});
  std::array<std::byte, 32> d{};
  for (std::size_t i = 0; i < d.size(); ++i)
    d[i] = static_cast<std::byte>(web_app::credentials::key[i]);
  auto key = web_app::tls_signer::from_private(d);
  crypto::wipe(d); // the key's copy on this stack (review M4R-3)
  if (!drbg || !key) {
    platform::print("tls: no DRBG (entropy) or a bad key\n");
    return 1;
  }
#ifdef VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS
  platform::print("tls: THROWAWAY credentials made for this build: no client trusts them "
                  "(VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS; CI and development only)\n");
#endif
  static crypto::hmac_drbg tls_drbg = std::move(*drbg);
  static const web_app::tls_signer tls_key = std::move(*key);
  // The leaf and its intermediates (review M4R-8); https_server checks the key against
  // the leaf.
  static const auto chain = web_app::compiled_chain();
  static uptime_clock tls_clock{&ex};
  static web_app::https_server<net::legacy::tcp_listener> https_srv(
      {.random = tls_drbg,
       .clock = tls::clock_ref(tls_clock),
       .credentials = web_app::tls_credentials(chain, tls_key)});
  auto secure = net::legacy::tcp_listen(st, 443);
  if (!secure)
    return 1;
  static env e{ex, st, *listener, *mdns_sock, dhcp, nic, https_srv, *secure};
#elif defined(VTR_WEB_APP_TEST_SERVICES)
  static env e{ex, st, *listener, *mdns_sock, dhcp, nic, *discard, *chargen};
#else
  static env e{ex, st, *listener, *mdns_sock, dhcp, nic};
#endif
  static web_app::app<env> a(e);
  host.on_change(&address_changed, &a);
  io::cancel_source stop;
  platform::idle_source idle;
  exec::run(ex, main_task(ex, irq, st, nic, dhcp, a, stop), idle, irq, nic, st);
  return 0;
}
