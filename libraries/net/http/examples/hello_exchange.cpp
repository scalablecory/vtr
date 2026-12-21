// hello.cpp's server on decision 0054's stream contract with every buffer waited for:
// io_uring sockets that receive through a provided-buffer ring over a source
// (uring::source_tcp_exchange_stream), seen by the server through
// io::stream_as_byte_stream, and the server's own buffers from sources too
// (http::serve_sources). A pool that runs out delays a connection until a buffer comes
// back, within the server's timeouts, where hello.cpp answers 503. The interop tests run
// against both. Usage: http_hello_exchange [port] (0 or absent: ephemeral; the port is
// printed on stdout).
#include "source_exchange_listener.hpp"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>

namespace {
namespace examples = vtr::http::examples;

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

template <std::uint32_t Size>
using pool_of = vtr::notifying_fixed_buffer_pool<Size, 64, examples::publish_release>;

// The server's buffers, 1.5 MiB: on the heap, not main's stack.
struct storage {
  explicit storage(vtr::exec::executor& ex) : requests(ex), responses(ex), receives(ex) {}
  examples::waitable_pool<pool_of<16384>> requests;
  examples::waitable_pool<pool_of<4096>> responses;
  examples::waitable_pool<pool_of<4096>> receives; // the buffer ring's
};
} // namespace

int main(int argc, char** argv) {
  vtr::uring::sized_ring<> ring;
  if (!ring.init())
    return 1;
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
  const auto pools = std::make_unique<storage>(ex);
  vtr::uring::selected_buffer_ring buffers(ring, pools->receives.source(), {.entries = 64});
  auto port = static_cast<std::uint16_t>(argc > 1 ? std::atoi(argv[1]) : 0);
  auto listener =
      examples::listen_with_sources(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port},
                                    buffers, pools->requests.source(), pools->responses.source());
  std::printf("%u\n", listener.local_endpoint().port());
  std::fflush(stdout);
  hello h;
  vtr::http::server_config cfg;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  // The selected ring is the loop's event source: it also finds freed native capacity.
  vtr::exec::run(ex, vtr::http::serve_sources(listener, ex, ex, h, cfg, stats, 48, stop.token()),
                 buffers);
}
