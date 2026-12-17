// A reverse proxy on io_uring kernel sockets: an http::server whose streaming handler
// forwards each request to an upstream server with an http::client, and the response back.
// Bodies are forwarded in pieces without an intermediate copy (proxy_app.hpp, which the
// simulated twin, sim.cpp, runs on the native stack).
//
//   reverse_proxy LISTEN_PORT UPSTREAM_ADDRESS UPSTREAM_PORT
//   reverse_proxy --self-test   an origin, the proxy and a client in this process: a GET,
//                               an upload of 100 KB and a 200 KB download through the proxy
#include "proxy_app.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

using namespace vtr;

namespace {
// From the system pages as they are used (decision 0113 item 7).
paged_buffer_pool<> conn_pool{16384};   // the proxy's and origin's request buffers
paged_buffer_pool<> resp_pool{4096};    // their response buffers
paged_buffer_pool<> client_pool{16384}; // the proxy's (and test's) client buffers

struct uring_connector {
  using stream_type = uring::legacy::tcp_stream;
  uring::ring* ring;
  auto operator()(io::ipv4_endpoint to, io::cancel_token t = {}) const {
    return uring::legacy::connect(*ring, to, t);
  }
};
using proxy_t = proxy_app::proxy_handler<uring_connector, exec::executor>;
} // namespace

int main(int argc, char** argv) {
  uring::sized_ring<> ring;
  if (!ring.init())
    return 2;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  const auto loopback = io::ipv4_address::from_octets(127, 0, 0, 1);
  const bool test = argc == 2 && std::strcmp(argv[1], "--self-test") == 0;
  if (!test && argc != 4) {
    std::fprintf(stderr, "usage: %s LISTEN_PORT UPSTREAM_ADDRESS UPSTREAM_PORT | --self-test\n",
                 argv[0]);
    return 2;
  }
  io::cancel_source stop;
  // The origin (self test only).
  proxy_app::origin_handler origin;
  proxy_app::server_state origin_state;
  origin_state.cfg.limits.max_body = 1 << 20;
  auto origin_l = uring::legacy::listen(ring, {loopback, 0});
  if (!origin_l)
    return 2;
  io::ipv4_endpoint upstream = origin_l->local_endpoint();
  if (!test) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (std::sscanf(argv[2], "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
      return 2;
    upstream = {
        io::ipv4_address::from_octets(static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b),
                                      static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(d)),
        static_cast<std::uint16_t>(std::atoi(argv[3]))};
  } else {
    ex.spawn(http::serve(*origin_l, ex, ex, conn_pool, resp_pool, origin, origin_state.cfg,
                         origin_state.stats, 8, stop.token()));
  }
  // The proxy.
  proxy_t proxy{uring_connector{&ring}, &ex, &client_pool, upstream};
  proxy.cfg.body_timeout = time::seconds(300); // an upstream body holds a connection this long
  proxy_app::server_state proxy_state;
  proxy_state.cfg.limits.max_body = 1 << 20;
  const auto port = test ? std::uint16_t{0} : static_cast<std::uint16_t>(std::atoi(argv[1]));
  auto proxy_l = uring::legacy::listen(ring, {test ? loopback : io::ipv4_address::any(), port});
  if (!proxy_l)
    return 2;
  int result = 0;
  if (test) {
    ex.spawn(http::serve(*proxy_l, ex, ex, conn_pool, resp_pool, proxy, proxy_state.cfg,
                         proxy_state.stats, 8, stop.token()));
    exec::run(ex,
              proxy_app::self_test(uring_connector{&ring}, ex, client_pool,
                                   proxy_l->local_endpoint(), proxy, &result),
              ring);
  } else {
    std::printf("proxying port %u\n", static_cast<unsigned>(proxy_l->local_endpoint().port()));
    std::fflush(stdout);
    exec::run(ex,
              http::serve(*proxy_l, ex, ex, conn_pool, resp_pool, proxy, proxy_state.cfg,
                          proxy_state.stats, 8, stop.token()),
              ring);
  }
  stop.request_cancel();
  exec::drain(ex, ring);
  return result;
}
