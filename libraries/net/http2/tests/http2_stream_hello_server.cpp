// HTTP/2 server (cleartext, prior knowledge: RFC 9113 3.3) on io_uring kernel sockets with
// a streaming handler: each request's body is read piece by piece as its DATA arrives (the
// stream's window reopened only as it is read), then answered with a greeting and the
// request's method, path and body size, as http2_hello answers. What h2spec's flow-control
// cases run against for the streaming kind (tests/interop_test.py).
// Usage: http2_stream_hello [port] (0 or absent: ephemeral; the port is printed on stdout).
#include <cstdio>
#include <cstdlib>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/uring/legacy.hpp>

namespace {
struct counter {
  // Reads the body to its end, then writes the answer. A body that fails (over max_body,
  // reset, stopped arriving) is the server's to answer: the handler only returns.
  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& head, Body& body, Out& out) {
    std::uint64_t size = 0;
    for (;;) {
      const auto piece = co_await body.read();
      if (!piece)
        co_return;
      if (piece->empty())
        break;
      size += piece->size();
    }
    char line[160];
    const int n = std::snprintf(line, sizeof line, "hello from vtr over h2: %.*s %.*s body %llu\n",
                                static_cast<int>(head.method.size()), head.method.data(),
                                static_cast<int>(head.target.size()), head.target.data(),
                                static_cast<unsigned long long>(size));
    const bool wrote = co_await out.write(std::string_view(line, n > 0 ? std::size_t(n) : 0));
    if (wrote)
      (void)co_await out.finish();
  }
};

// Two buffers per connection (input and output: a frame of 16384 octets and its header
// fit) and up to five per stream's body while it arrives; one per response piece.
vtr::fixed_buffer_pool<32768, 256> conn_pool;
vtr::fixed_buffer_pool<4096, 128> resp_pool;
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
  counter handler;
  vtr::http2::server_config cfg;
  cfg.limits.max_body = 16384;
  cfg.protocol.max_concurrent_streams = 100; // h2spec opens more than are announced (5.1.2)
  vtr::http2::server_stats stats;
  vtr::io::cancel_source stop;
  // At most 32 connections.
  vtr::exec::run(ex,
                 vtr::http2::serve(*listener, ex, ex, conn_pool, resp_pool, handler, cfg, stats, 32,
                                   stop.token()),
                 ring);
}
