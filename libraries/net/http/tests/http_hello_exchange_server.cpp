// http_hello_server.cpp's server on decision 0054's stream contract: io_uring sockets that receive
// through a provided-buffer ring (uring::tcp_exchange_stream), seen by the unchanged HTTP server
// through io::stream_as_byte_stream (http_exchange_listener.hpp). The interop tests run against
// both. Usage: http_hello_exchange [port] (0 or absent: ephemeral; the port is printed on stdout).
#include "http_exchange_listener.hpp"

#include <cstdio>
#include <cstdlib>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>

namespace {
// The same answer as hello.cpp's, which the interop tests check.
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
vtr::fixed_buffer_pool<4096, 64> receive_pool; // the buffer ring's
} // namespace

int main(int argc, char** argv) {
  vtr::uring::ring ring;
  if (!ring.init())
    return 1;
  vtr::uring::buffer_ring buffers(ring, receive_pool, {.entries = 64});
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
  auto port = static_cast<std::uint16_t>(argc > 1 ? std::atoi(argv[1]) : 0);
  vtr::http::examples::legacy_exchange_listener listener(vtr::http::examples::exchange_listener(
      vtr::uring::tcp_listener::listen(ring,
                                       {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port}),
      buffers));
  std::printf("%u\n", listener.local_endpoint().port());
  std::fflush(stdout);
  hello h;
  vtr::http::server_config cfg;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  vtr::exec::run(
      ex, vtr::http::serve(listener, ex, ex, conn_pool, resp_pool, h, cfg, stats, 48, stop.token()),
      ring);
}
