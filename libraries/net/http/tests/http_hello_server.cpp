// HTTP server on io_uring kernel sockets: answers every request with a greeting and the
// request's method and path. Usage: http_hello [port] (0 or absent: ephemeral; the port is
// printed on stdout).
#include <cstdio>
#include <cstdlib>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/http/server.hpp>
#include <vtr/uring/legacy.hpp>

namespace {
struct hello {
  void operator()(const vtr::http::request& rq, vtr::http::response& rs) {
    rs.write("hello from vtr: ");
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.path());
    rs.write(" body ");
    rs.write_number(rq.body.size());
    rs.write("\n");
  }
};

vtr::fixed_buffer_pool<16384, 64> conn_pool;
vtr::fixed_buffer_pool<4096, 64> resp_pool;
} // namespace

int main(int argc, char** argv) {
  vtr::uring::ring ring;
  if (!ring.init())
    return 1;
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
  auto port = static_cast<std::uint16_t>(argc > 1 ? std::atoi(argv[1]) : 0);
  auto listener =
      vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!listener)
    return 1;
  std::printf("%u\n", listener->local_endpoint().port());
  std::fflush(stdout);
  hello h;
  vtr::http::server_config cfg;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  vtr::exec::run(
      ex,
      vtr::http::serve(*listener, ex, ex, conn_pool, resp_pool, h, cfg, stats, 48, stop.token()),
      ring);
}
