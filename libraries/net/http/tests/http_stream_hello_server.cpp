// HTTP/1.1 server on io_uring kernel sockets with a streaming handler that writes text: each
// request's body is read piece by piece, then answered with a greeting and the request's method,
// path and body size, as http_hello answers. Its size is what a program with a text stream and
// without rooms (vtr/http/room.hpp) pays.
// Usage: http_stream_hello [port] (0 or absent: ephemeral; the port is printed on stdout).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/http/server.hpp>
#include <vtr/uring/legacy.hpp>

namespace {
struct counter {
  // A body that fails is the server's to answer: the handler only returns.
  vtr::task<void> stream(const vtr::http::request_head& head, auto& body, auto& out) {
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
    const int n = std::snprintf(line, sizeof line, "hello from vtr: %.*s %.*s body %llu\n",
                                static_cast<int>(head.method.size()), head.method.data(),
                                static_cast<int>(head.target.size()), head.target.data(),
                                static_cast<unsigned long long>(size));
    const std::size_t length = n > 0 ? static_cast<std::size_t>(n) : 0;
    (void)co_await out.write(std::string_view(line, std::min(length, sizeof line - 1)));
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
  counter handler;
  vtr::http::server_config cfg;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  vtr::exec::run(ex,
                 vtr::http::serve(*listener, ex, ex, conn_pool, resp_pool, handler, cfg, stats, 48,
                                  stop.token()),
                 ring);
}
