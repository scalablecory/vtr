// HTTP/2 server (cleartext, prior knowledge: RFC 9113 3.3) on io_uring kernel sockets:
// answers every request with a greeting and the request's method, path and body size.
// Usage: http2_hello [port] (0 or absent: ephemeral; the port is printed on stdout).
#include <cstdio>
#include <cstdlib>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/uring/net.hpp>

namespace {
struct hello {
  void operator()(const vtr::http::request& rq, vtr::http::response& rs) {
    rs.write("hello from vtr over h2: ");
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.path());
    rs.write(" body ");
    rs.write_number(rq.body.size());
    rs.write("\n");
  }
};

// Two buffers per connection (input and output: a frame of 16384 octets and its header
// fit) and one per request with a body; one per response.
vtr::fixed_buffer_pool<32768, 128> conn_pool;
vtr::fixed_buffer_pool<4096, 128> resp_pool;
} // namespace

int main(int argc, char** argv) {
  vtr::uring::sized_ring<> ring;
  if (!ring.init())
    return 1;
  vtr::uring::monotonic_clock clock;
  vtr::exec::fixed_executor<256> ex{vtr::time::clock_ref(clock)};
  auto port = static_cast<std::uint16_t>(argc > 1 ? std::atoi(argv[1]) : 0);
  auto l = vtr::uring::tcp_listener::listen(
      ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!l)
    return 1;
  std::printf("%u\n", l->local_endpoint().port());
  std::fflush(stdout);
  hello h;
  vtr::http2::server_config cfg;
  cfg.limits.max_body = 16384;
  vtr::http2::server_stats stats;
  vtr::io::cancel_source stop;
  // At most 32 connections, 100 streams each (the default storage).
  vtr::exec::run(ex,
                 vtr::http2::serve(*l, ex, ex, conn_pool, resp_pool, h, cfg, stats, 32,
                                   stop.token()),
                 ring);
}
