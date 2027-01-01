// Composition root: Linux process running the native TCP/IP stack on a TAP device driven by
// io_uring. The same stack, DHCP client and app as the bootable image; only the packet
// device and the run loop's blocking source differ. The development vehicle for the no-OS
// path. Usage: web_app_tap --interface tap0 [--port 80] [--hostname vtr]
// [--lease-file path]
// The TLS builds (web_app_tap_tls, and web_app_tap_tls_test with /stats; VTR_WEB_APP_TLS)
// also serve HTTPS (https.hpp) with credentials from files (the Linux web host's
// <vtr/web_host/linux_tls.hpp>):
//   web_app_tap_tls ... --tls-chain FILE --tls-key FILE [--https-port 443]
#include "app.hpp"
#include "linux_common.hpp"
#include "native.hpp"
#include "report_net.hpp"
#ifdef VTR_WEB_APP_TLS
#include "https.hpp"

#include <vtr/web_host/linux_tls.hpp>
namespace tls_files = vtr::web::linux_host;
#endif

#include <vtr/allocators/new_or_crash.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/uring/tap.hpp>

using namespace vtr;
namespace lh = web_app::linux_host;

namespace {
// The pools take slabs from the system pages as they are used and give them back with one
// spare (decision 0113 item 7); the counts that bound them are the stack's and the server's
// limits, not the pools'.
paged_buffer_pool<> conn_pool{16384};
paged_buffer_pool<> resp_pool{4096};
paged_buffer_pool<> mdns_pool{2048};
paged_buffer_pool<> dhcp_pool{2048};
paged_buffer_pool<> tx_pool{2048};
paged_buffer_pool<> reasm_pool{9216};
paged_buffer_pool<> rx_pool{2048};
constexpr int rx_reads = 4; // receive loops, each with one read in flight
net::tcp_buffer_pools<> tcp_buffers{native_tcp_rx, native_tcp_tx};

// The lease (address and server) in a small file, so a restart confirms it with
// INIT-REBOOT instead of discovering again. Without --lease-file nothing is stored.
struct file_lease_store {
  const char* path = nullptr;
  std::optional<dhcp::stored_lease> load() noexcept {
    if (!path)
      return std::nullopt;
    std::FILE* f = std::fopen(path, "r");
    if (!f)
      return std::nullopt;
    unsigned a = 0, s = 0; // address and server as 32-bit hex words
    const int n = std::fscanf(f, "%x %x", &a, &s);
    std::fclose(f);
    if (n != 2)
      return std::nullopt;
    return dhcp::stored_lease{io::ipv4_address{a}, io::ipv4_address{s}};
  }
  void save(const dhcp::stored_lease& l) noexcept {
    if (!path)
      return;
    std::FILE* f = std::fopen(path, "w");
    if (!f)
      return;
    std::fprintf(f, "%08x %08x\n", l.address.value, l.server.value);
    std::fclose(f);
  }
  void clear() noexcept {
    if (path)
      std::remove(path);
  }
};

using dhcp_client =
    dhcp::client<net::legacy::udp_socket, exec::executor, notifying_dhcp_host, file_lease_store>;

struct env {
  exec::executor& ex;
  net::stack& st;
  net::legacy::tcp_listener& listener;
  net::legacy::udp_socket& mdns;
  dhcp_client& dhcp;
  const char* host;
  const uring::ring& ring;
  const uring::tap_device& tap;
#ifdef VTR_WEB_APP_TEST_SERVICES
  // The test build (web_app_tap_test) also serves TCP discard, chargen and /stats.
  net::legacy::tcp_listener& discard;
  net::legacy::tcp_listener& chargen;
  static constexpr bool stats_route = true;
  net::legacy::tcp_listener& discard_listener() { return discard; }
  net::legacy::tcp_listener& chargen_listener() { return chargen; }
#endif
#ifdef VTR_WEB_APP_TLS
#ifdef VTR_WEB_APP_TLS_TEST
  // The TLS test build (web_app_tap_tls_test) serves /stats (its tests read the https and
  // frame counters there); as the shipped web_app_tap, web_app_tap_tls does not (review
  // M4R-7). No TLS build serves the bulk services.
  static constexpr bool stats_route = true;
#endif
  web_app::https_server<net::legacy::tcp_listener>& tls;
  net::legacy::tcp_listener& secure;
  web_app::https_server<net::legacy::tcp_listener>& https() { return tls; }
  net::legacy::tcp_listener& https_listener() { return secure; }
#endif

  // Address changes come from the DHCP host's hook (address_changed below).
  static constexpr bool address_events = true;

  exec::executor& timers() { return ex; }
  exec::executor& spawner() { return ex; }
  net::legacy::tcp_listener& http_listener() { return listener; }
  net::legacy::udp_socket& mdns_socket() { return mdns; }
  io::ipv4_address address() const noexcept { return st.interface().address; }
  bool on_link(io::ipv4_address a) const noexcept { return st.interface().on_link(a); }
  buffer_pool& conn_pool() { return ::conn_pool; }
  buffer_pool& resp_pool() { return ::resp_pool; }
  buffer_pool& mdns_pool() { return ::mdns_pool; }
  const char* name() const { return "linux-native-tap"; }
  std::int64_t unix_time() const { return web_app::linux_host::unix_time(); }
  const char* hostname() const { return host; }
  random::generator& rng() { return lh::root_rng(); }
  task<void> configure_network(io::cancel_token stop) { co_await dhcp.run(stop); }

  template <class Emit>
  void report_counters(Emit&& emit) const {
    web_app::report::stack(emit, st);
    web_app::report::dhcp(emit, dhcp.stats());
    const auto& t = tap.stats();
    const telemetry::counter tc[] = {
        {"tx_frames", t.tx_frames}, {"tx_dropped", t.tx_dropped}, {"tx_errors", t.tx_errors}};
    emit("tap", std::span<const telemetry::counter>(tc));
    lh::report_ring(emit, ring);
    web_app::report::executor(emit, ex);
    web_app::report::pool(emit, "pool.conn", ::conn_pool);
    web_app::report::pool(emit, "pool.resp", ::resp_pool);
    web_app::report::pool(emit, "pool.mdns", ::mdns_pool);
    web_app::report::pool(emit, "pool.dhcp", ::dhcp_pool);
    web_app::report::pool(emit, "pool.tx", ::tx_pool);
    web_app::report::pool(emit, "pool.rx", ::rx_pool);
    web_app::report::pool(emit, "pool.reasm", ::reasm_pool);
  }
};

// The DHCP host's hook: the address changed (bound, or given up).
void address_changed(void* ctx) noexcept {
  auto& a = *static_cast<web_app::app<env>*>(ctx);
  char text[16];
  text[io::format(a.env->address(), text)] = 0;
  lh::say("address %s\n", text);
  a.address_changed();
}

task<void> main_task(exec::executor& ex, uring::ring& ring, net::stack& st, uring::tap_device& tap,
                     web_app::app<env>& a, io::cancel_source& stop) {
  ex.spawn(lh::watch_signals(ring, stop));
  // Several reads outstanding on the TAP descriptor, so a burst of frames does not pay a
  // completion-resume-resubmit round trip per frame.
  for (int i = 0; i < rx_reads; ++i)
    ex.spawn(net::receive_loop(st, tap, rx_pool, stop.token()));
  co_await a.run(stop.token());
}
} // namespace

int main(int argc, char** argv) {
  const auto opt = lh::parse(argc, argv);
#ifdef VTR_WEB_APP_TLS
  // The credentials first: a bad option, chain or key exits before anything is opened
  // (m1_tls_startup_refused).
  const auto topt = tls_files::parse_tls(argc, argv);
  static tls_files::tls_material material;
  tls_files::load_tls(topt, material);
#endif
  lh::install_signals();
  uring::ring ring;
  if (!ring.init())
    return 1;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  const io::mac_address mac{{0x02, 0x76, 0x74, 0x72, 0x00, 0x01}};
  auto tap = uring::tap_device::open(ring, opt.interface, mac);
  if (!tap) {
    std::fprintf(stderr, "cannot open TAP %s\n", opt.interface);
    return 1;
  }
  net::stack_config cfg{.secret = lh::new_key()};
  cfg.mac = mac;
  apply_native_config(cfg);
  native_stack st(cfg, native_limits, time::clock_ref(clock), tx_pool, tcp_buffers.pools());
  net::attach_device(st, *tap);
  st.enable_reassembly(reasm_pool);
  auto listener = net::legacy::tcp_listen(st, opt.port);
  auto mdns_sock = net::legacy::udp_bind(st, mdns::port);
  auto dhcp_sock = net::legacy::udp_bind(st, dhcp::client_port);
  if (!listener || !mdns_sock || !dhcp_sock)
    return 1;
#ifdef VTR_WEB_APP_TEST_SERVICES
  auto discard = net::legacy::tcp_listen(st, opt.discard_port);
  auto chargen = net::legacy::tcp_listen(st, opt.chargen_port);
  if (!discard || !chargen)
    return 1;
#endif
  st.join_group(mdns::group);
  notifying_dhcp_host host(st);
  dhcp::config dc{.seed = lh::new_key()};
  dc.hostname = opt.hostname;
  // With a lease file, stopping keeps the lease for the next start instead of releasing it.
  dc.release_on_stop = opt.lease_file == nullptr;
  dhcp_client dhcp(*dhcp_sock, ex, host, mac, dhcp_pool, dc, file_lease_store{opt.lease_file});
  net::report_address_loss(st, dhcp);
#ifdef VTR_WEB_APP_TLS
  auto& tls =
      tls_files::https_server_for<net::legacy::tcp_listener, web_app::frame_source>(material);
  auto secure = net::legacy::tcp_listen(st, topt.port);
  if (!secure)
    return 1;
  env e{ex, st, *listener, *mdns_sock, dhcp, opt.hostname, ring, *tap, tls, *secure};
#elif defined(VTR_WEB_APP_TEST_SERVICES)
  env e{ex, st, *listener, *mdns_sock, dhcp, opt.hostname, ring, *tap, *discard, *chargen};
#else
  env e{ex, st, *listener, *mdns_sock, dhcp, opt.hostname, ring, *tap};
#endif
  web_app::app<env> a(e);
  host.on_change(&address_changed, &a);
#ifdef VTR_WEB_APP_TLS
  lh::say("ready port %u, https port %u\n", static_cast<unsigned>(opt.port),
          static_cast<unsigned>(topt.port));
#else
  lh::say("ready port %u\n", static_cast<unsigned>(opt.port));
#endif
  io::cancel_source stop, cut;
  a.http_cfg.cut = cut.token();
  exec::run(ex, main_task(ex, ring, st, *tap, a, stop), ring, st);
  // Spawned tasks (connections, the receive loop) end on the stop, those whose client takes no
  // answer on the cut; the ring and the TAP must not resume them after the executor is gone.
  stop.request_cancel();
  exec::executor::deadline last_answers(ex, cut, ex.now() + lh::last_answers);
  exec::drain(ex, ring, st);
  a.counters(web_app::report::to_sink{lh::to_stderr, nullptr});
  return 0;
}
