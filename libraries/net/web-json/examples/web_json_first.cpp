// Serves the house's API on this machine, port 8080 or the one given. Ends with Ctrl-C.
#include "house.hpp"
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/web/router.hpp>

int main(int argc, char** argv) {
  house home;
  home.rooms.push_back({.id = 0, .name = "kitchen", .wanted = 21, .measured = 19.5});
  web::router<house_api, house> app(home);

  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  std::uint16_t port = 8080;
  if (argc > 1 &&
      std::from_chars(argv[1], argv[1] + std::strlen(argv[1]), port).ec != std::errc{}) {
    std::println(stderr, "{} is no port", argv[1]);
    return 1;
  }
  auto listener =
      vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!listener) {
    std::println(stderr, "cannot listen on port {}", port);
    return 1;
  }
  std::println("http://127.0.0.1:{}/rooms", listener->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> requests{16384};
  vtr::paged_buffer_pool<> answers{4096};
  const vtr::http::server_config config;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  constexpr unsigned connections = 48;
  vtr::exec::run(executor,
                 vtr::http::serve(*listener, executor, executor, requests, answers, app, config,
                                  stats, connections, stop.token()),
                 ring);
}
