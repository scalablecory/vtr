// A weather station (station.hpp) served over HTTP/2 and HTTP/1.1 at once, one handler for
// both, on io_uring's sockets. HTTP/2 is cleartext with prior knowledge (h2c): a client
// that knows the port speaks it. Usage: http2_first [H2_PORT [H1_PORT]] (0: any free one);
// ends with Ctrl-C. Try: curl --http2-prior-knowledge http://127.0.0.1:8082/reading
#include "station.hpp"
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

int main(int argc, char** argv) {
  std::uint16_t ports[2] = {8082, 8080}; // HTTP/2, HTTP/1.1
  for (int i = 1; i < argc && i <= 2; ++i) {
    const char* end = argv[i] + std::strlen(argv[i]);
    const auto [last, ec] = std::from_chars(argv[i], end, ports[i - 1]);
    if (ec != std::errc{} || last != end) { // all digits, and in range
      std::println(stderr, "{} is no port", argv[i]);
      return 1;
    }
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  const auto loopback = vtr::io::ipv4_address::from_octets(127, 0, 0, 1);
  auto h2 = vtr::uring::legacy::listen(ring, {loopback, ports[0]});
  auto h1 = vtr::uring::legacy::listen(ring, {loopback, ports[1]});
  if (!h2 || !h1) {
    std::println(stderr, "cannot listen on ports {} and {}", ports[0], ports[1]);
    return 1;
  }
  std::println("h2c://127.0.0.1:{} http://127.0.0.1:{}", h2->local_endpoint().port(),
               h1->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  // One pair of pools for both versions: a connection's input and output buffers (a
  // frame longer than one is taken in pieces), and a response's pieces.
  vtr::paged_buffer_pool<> connections{16384};
  vtr::paged_buffer_pool<> answers{4096};
  station handler;
  vtr::io::cancel_source stop;
  constexpr unsigned most = 32; // connections of each version at once

  const vtr::http::server_config h1_config;
  vtr::http::server_stats h1_stats;
  executor.spawn(vtr::http::serve(*h1, executor, executor, connections, answers, handler, h1_config,
                                  h1_stats, most, stop.token()));

  vtr::http2::server_config h2_config; // a connection has as many streams as its client opens
  // A head within 10 s of its first octet, as HTTP/1.1's; with its body 40 s: none unless set.
  h2_config.head_timeout = vtr::time::seconds(10);
  h2_config.request_timeout = vtr::time::seconds(40);
  // A response held back by a closed window for 30 s, as HTTP/1.1's write_timeout: reset.
  h2_config.window_timeout = vtr::time::seconds(30);
  vtr::http2::server_stats h2_stats;
  vtr::exec::run(executor,
                 vtr::http2::serve(*h2, executor, executor, connections, answers, handler,
                                   h2_config, h2_stats, most, stop.token()),
                 ring);
  // serve() returns only when it cannot go on: its config is not valid, or accept failed.
  std::println(stderr, "the HTTP/2 server stopped");
  return 1;
}
