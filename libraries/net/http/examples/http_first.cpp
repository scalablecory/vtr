// Counts the lines and words of a text sent to it, however large: the text is read as it
// arrives and never held whole (word_counter.hpp). Serves on 127.0.0.1, port 8080 or the
// one given; ends with Ctrl-C. Try: curl --data-binary @book.txt http://127.0.0.1:8080/count
#include "word_counter.hpp"
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

int main(int argc, char** argv) {
  std::uint16_t port = 8080;
  if (argc > 1) {
    const char* end = argv[1] + std::strlen(argv[1]);
    const auto [last, ec] = std::from_chars(argv[1], end, port);
    if (ec != std::errc{} || last != end) { // all digits, and in range
      std::println(stderr, "{} is no port", argv[1]);
      return 1;
    }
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
  std::println("http://127.0.0.1:{}/count", listener->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> requests{16384}; // a connection's buffer: its head, then its body
  vtr::paged_buffer_pool<> answers{4096};   // a response's
  vtr::http::server_config config;
  config.limits.max_body = 1ull << 30;           // a text of up to 1 GiB; 64 KiB unless said
  config.body_timeout = vtr::time::seconds(600); // all of it within 10 min; 30 s unless said
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  word_counter counter;
  constexpr unsigned connections = 64; // at once; the next one is answered 503
  vtr::exec::run(executor,
                 vtr::http::serve(*listener, executor, executor, requests, answers, counter, config,
                                  stats, connections, stop.token()),
                 ring);
}
