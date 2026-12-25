// The lamps of a house over HTTP (lamps.hpp): read them, switch them, and follow their
// changes as server-sent events. Serves on 127.0.0.1, port 8080 or the one given; ends
// with Ctrl-C. Try: curl -X POST http://127.0.0.1:8080/lamps/1/on
#include "lamps.hpp"
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/web/events.hpp>

// guide: events
// Sends the lamps as an event when they have changed, looking ten times a second, for as
// long as the client listens.
vtr::task<void> follow(web::event_writer& events, house& home, vtr::exec::executor& loop) {
  std::uint64_t seen = ~std::uint64_t{0};
  for (;;) {
    if (home.changes != seen) {
      seen = home.changes;
      char text[64];
      const int n = std::snprintf(text, sizeof text, "hall=%d kitchen=%d porch=%d",
                                  home.lamps[0].on, home.lamps[1].on, home.lamps[2].on);
      if (!co_await events.send({.data = std::string_view(text, static_cast<std::size_t>(n))}))
        co_return; // the client has gone
    }
    if (!co_await loop.sleep_for(vtr::time::milliseconds(100), events.stop()))
      co_return; // the client has gone, or the server stops
  }
}

struct site : web::routes<lamp_routes, web::events<"/changes", follow>> {};
// guide: end

int main(int argc, char** argv) {
  std::uint16_t port = 8080;
  if (argc > 1 &&
      std::from_chars(argv[1], argv[1] + std::strlen(argv[1]), port).ec != std::errc{}) {
    std::println(stderr, "{} is no port", argv[1]);
    return 1;
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  auto listener =
      vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!listener) {
    std::println(stderr, "cannot listen on port {}", port);
    return 1;
  }
  std::println("http://127.0.0.1:{}/lamps", listener->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  house home;
  web::router<site, house, vtr::exec::executor> app(home, executor);

  vtr::paged_buffer_pool<> requests{16384}; // a connection's buffer
  vtr::paged_buffer_pool<> answers{4096};   // a response's
  const vtr::http::server_config config;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  constexpr unsigned connections = 64; // at once; the next one is answered 503
  vtr::exec::run(executor,
                 vtr::http::serve(*listener, executor, executor, requests, answers, app, config,
                                  stats, connections, stop.token()),
                 ring);
}
