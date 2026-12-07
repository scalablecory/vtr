// Composition root: Linux process on io_uring kernel sockets. The OS owns the address, so
// there is no DHCP client (and no native stack, driver or platform code) in this binary.
// Usage: web_app_linux --interface eth0 [--port 80] [--hostname vtr]
#include "app.hpp"
#include "linux_common.hpp"

#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;
namespace lh = web_app::linux_host;

namespace {
fixed_buffer_pool<16384, 40> conn_pool;
fixed_buffer_pool<4096, 40> resp_pool;
fixed_buffer_pool<2048, 16> mdns_pool;

struct env {
  exec::executor& ex;
  uring::tcp_listener& listener;
  uring::udp_socket& mdns;
  io::ipv4_address addr;
  const char* host;
  uring::tcp_listener& discard;
  uring::tcp_listener& chargen;

  exec::executor& timers() { return ex; }
  exec::executor& spawner() { return ex; }
  uring::tcp_listener& http_listener() { return listener; }
  uring::tcp_listener& discard_listener() { return discard; }
  uring::tcp_listener& chargen_listener() { return chargen; }
  uring::udp_socket& mdns_socket() { return mdns; }
  io::ipv4_address address() const noexcept { return addr; }
  buffer_pool& conn_pool() { return ::conn_pool; }
  buffer_pool& resp_pool() { return ::resp_pool; }
  buffer_pool& mdns_pool() { return ::mdns_pool; }
  const char* name() const { return "linux-sockets"; }
  std::int64_t unix_time() const { return web_app::linux_host::unix_time(); }
  const char* hostname() const { return host; }
  random::generator& rng() { return lh::root_rng(); }
};

task<void> main_task(exec::executor& ex, web_app::app<env>& a, io::cancel_source& stop) {
  ex.spawn(lh::watch_signals(ex, stop));
  co_await a.run(stop.token());
}
} // namespace

int main(int argc, char** argv) {
  const auto opt = lh::parse(argc, argv);
  lh::install_signals();
  uring::ring ring;
  if (!ring.init())
    return 1;
  uring::monotonic_clock clock;
  exec::fixed_executor<256> ex{time::clock_ref(clock)};
  auto addr = uring::interface_address(opt.interface);
  if (!addr) {
    std::fprintf(stderr, "no IPv4 address on %s\n", opt.interface);
    return 1;
  }
  auto listener = uring::tcp_listener::listen(ring, {io::ipv4_address::any(), opt.port});
  uring::udp_options uo;
  uo.reuse_address = true;
  uo.multicast_group = mdns::group;
  uo.multicast_interface = *addr;
  auto sock = uring::udp_socket::bind(ring, {io::ipv4_address::any(), mdns::port}, uo);
  auto discard = uring::tcp_listener::listen(ring, {io::ipv4_address::any(), opt.discard_port});
  auto chargen = uring::tcp_listener::listen(ring, {io::ipv4_address::any(), opt.chargen_port});
  if (!listener || !sock || !discard || !chargen) {
    std::fprintf(stderr, "cannot open sockets\n");
    return 1;
  }
  env e{ex, *listener, *sock, *addr, opt.hostname, *discard, *chargen};
  web_app::app<env> a(e);
  char text[16];
  text[io::format(*addr, text)] = 0;
  lh::say("ready %s port %u\n", text, static_cast<unsigned>(listener->local_endpoint().port));
  io::cancel_source stop;
  exec::run(ex, main_task(ex, a, stop), ring);
  const telemetry::counter http_c[] = {{"requests", a.http_stats.requests},
                                       {"connections", a.http_stats.connections},
                                       {"bad_requests", a.http_stats.bad_requests}};
  const auto& m = a.responder.stats();
  const telemetry::counter mdns_c[] = {{"queries", m.queries},
                                       {"probes", m.probes},
                                       {"announcements", m.announcements},
                                       {"legacy_unicast", m.legacy_unicast},
                                       {"conflicts", m.conflicts}};
  telemetry::dump("http", http_c, lh::to_stderr, nullptr);
  telemetry::dump("mdns", mdns_c, lh::to_stderr, nullptr);
  return 0;
}
