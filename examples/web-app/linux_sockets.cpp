// Composition root: Linux process on io_uring kernel sockets. The OS owns the address, so
// there is no DHCP client (and no native stack, driver or platform code) in this binary.
// Usage: web_app_linux --interface eth0 [--port 80] [--hostname vtr]
// The TLS build (web_app_linux_tls, VTR_WEB_APP_TLS) also serves HTTPS (https.hpp) with
// credentials from files (the Linux web host's <vtr/web_host/linux_tls.hpp>):
//   web_app_linux_tls ... --tls-chain FILE --tls-key FILE [--https-port 443]
#include "app.hpp"
#include "linux_common.hpp"
#ifdef VTR_WEB_APP_TLS
#include "host_https_reports.hpp"
#include "https.hpp"

#include <vtr/web_host/linux_tls.hpp>
namespace tls_files = vtr::web::linux_host;
#endif

#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/web_host/waiting_buffers.hpp>

using namespace vtr;
namespace lh = web_app::linux_host;

namespace {
// The HTTP and HTTPS connections' buffers, which they wait for when memory is out
// (decision 0123), and a listener whose streams carry them.
using http_buffers = web_host::waiting_buffers<>;
using http_listener_type = http_buffers::listener_type<uring::legacy::tcp_listener>;
#ifdef VTR_WEB_APP_TLS
using hosted_tls_server =
    web_host::https_server<http_listener_type, web_app::frame_source, web_app::host_https_reports>;
#endif
// Slabs from the system pages as they are used, given back with one spare (decision 0113
// item 7), as http_buffers' are; the server's limits bound them.
paged_buffer_pool<> mdns_pool{2048};

struct env {
  exec::executor& ex;
  http_buffers& buffers;
  http_listener_type& listener;
  uring::legacy::udp_socket& mdns;
  io::ipv4_address addr;
  const char* host;
  uring::legacy::tcp_listener& discard;
  uring::legacy::tcp_listener& chargen;
  const uring::ring& ring;
#ifdef VTR_WEB_APP_TLS
  hosted_tls_server& tls;
  http_listener_type& secure;
  hosted_tls_server& https() { return tls; }
  http_listener_type& https_listener() { return secure; }
#endif

  static constexpr bool stats_route = true;
  static constexpr bool waits_for_buffers = true;
  exec::executor& timers() { return ex; }
  exec::executor& spawner() { return ex; }
  http_listener_type& http_listener() { return listener; }
  uring::legacy::tcp_listener& discard_listener() { return discard; }
  uring::legacy::tcp_listener& chargen_listener() { return chargen; }
  uring::legacy::udp_socket& mdns_socket() { return mdns; }
  io::ipv4_address address() const noexcept { return addr; }
  buffer_pool& conn_pool() { return buffers.conn_pool(); }
  buffer_pool& resp_pool() { return buffers.resp_pool(); }
  buffer_pool& mdns_pool() { return ::mdns_pool; }
  const char* name() const { return "linux-sockets"; }
  std::int64_t unix_time() const { return web_app::linux_host::unix_time(); }
  const char* hostname() const { return host; }
  random::generator& rng() { return lh::root_rng(); }

  template <class Emit>
  void report_counters(Emit&& emit) const {
    lh::report_ring(emit, ring);
    web_app::report::executor(emit, ex);
    web_app::report::pool(emit, "pool.conn", buffers.conn_pool());
    web_app::report::pool(emit, "pool.resp", buffers.resp_pool());
    web_app::report::pool(emit, "pool.mdns", ::mdns_pool);
  }
};

task<void> main_task(exec::executor& ex, uring::ring& ring, web_app::app<env>& a,
                     io::cancel_source& stop) {
  ex.spawn(lh::watch_signals(ring, stop));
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
  uring::sized_ring<> ring;
  if (!ring.init())
    return 1;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  auto addr = uring::interface_address(opt.interface);
  if (!addr) {
    std::fprintf(stderr, "no IPv4 address on %s\n", opt.interface);
    return 1;
  }
  // Static: outlives the ring, whose operations can hold leases until it is destroyed.
  static http_buffers buffers(ex, 16384, 4096);
  auto plain = uring::legacy::listen(ring, {io::ipv4_address::any(), opt.port});
  uring::udp_options uo;
  uo.reuse_address = true;
  uo.multicast_group = mdns::group;
  uo.multicast_interface = *addr;
  auto sock = uring::legacy::bind(ring, {io::ipv4_address::any(), mdns::port}, uo);
  auto discard = uring::legacy::listen(ring, {io::ipv4_address::any(), opt.discard_port});
  auto chargen = uring::legacy::listen(ring, {io::ipv4_address::any(), opt.chargen_port});
  if (!plain || !sock || !discard || !chargen) {
    std::fprintf(stderr, "cannot open sockets\n");
    return 1;
  }
  http_listener_type listener = buffers.carry(std::move(*plain));
#ifdef VTR_WEB_APP_TLS
  auto& tls = tls_files::https_server_for<http_listener_type, web_app::frame_source,
                                          web_app::host_https_reports>(material);
  auto plain_secure = uring::legacy::listen(ring, {io::ipv4_address::any(), topt.port});
  if (!plain_secure) {
    std::fprintf(stderr, "cannot open the HTTPS socket\n");
    return 1;
  }
  http_listener_type secure = buffers.carry(std::move(*plain_secure));
  env e{ex, buffers, listener, *sock, *addr, opt.hostname, *discard, *chargen, ring, tls, secure};
#else
  env e{ex, buffers, listener, *sock, *addr, opt.hostname, *discard, *chargen, ring};
#endif
  web_app::app<env> a(e);
  char text[16];
  text[io::format(*addr, text)] = 0;
  lh::say("ready %s port %u\n", text, static_cast<unsigned>(listener.local_endpoint().port()));
  io::cancel_source stop;
  exec::run(ex, main_task(ex, ring, a, stop), ring);
  // Spawned tasks (connections, the signal watcher) end on the stop; the ring must not
  // resume them after the executor is gone.
  stop.request_cancel();
  exec::drain(ex, ring);
  a.counters(web_app::report::to_sink{lh::to_stderr, nullptr});
  return 0;
}
