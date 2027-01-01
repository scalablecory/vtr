// A bill whose first line is its total: the lines are made first, and the total, which is known
// only then, is written in front of them, all in the response's own buffer. Serves on
// 127.0.0.1, port 8080 or the one given; ends with Ctrl-C.
// Try: curl -i http://127.0.0.1:8080/
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <span>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

// guide: bill
struct item {
  const char* name;
  unsigned cents;
};
constexpr item items[] = {{"coffee", 320}, {"bread", 410}, {"two eggs", 260}};

// "bread                4.10" and a line's end, into `to`; how long it is.
std::size_t put_line(std::span<std::byte> to, const char* name, unsigned cents) {
  const int n = std::snprintf(reinterpret_cast<char*>(to.data()), to.size(), "%-16s%5u.%02u\n",
                              name, cents / 100, cents % 100);
  return static_cast<std::size_t>(n);
}

struct bill {
  vtr::task<void> stream(const vtr::http::request_head&, auto&, vtr::http::room_stream auto& out) {
    auto page = co_await out.send_room(); // a buffer of `answers`, less some 100 bytes
    if (!page)
      co_return; // the client has gone, asked with HEAD, or there is no memory
    constexpr std::size_t line = 32;
    vtr::http::slice total = page.slice(0, line);
    vtr::http::slice rows = page.slice(line, std::size(items) * line);
    std::size_t used = 0;
    unsigned cents = 0;
    for (const item& each : items) {
      used += put_line(rows.bytes().subspan(used), each.name, each.cents);
      cents += each.cents;
    }
    const std::size_t size = put_line(total.bytes(), "To pay", cents);
    // The order of the writes is the order of the page. `first` leaves out what wasn't filled.
    out.write(std::move(total).first(size));
    out.write(std::move(rows).first(used));
  }
};
// guide: end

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
  std::println("http://127.0.0.1:{}/", listener->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> requests{16384};
  vtr::paged_buffer_pool<> answers{4096};
  const vtr::http::server_config config;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  bill bills;
  constexpr unsigned connections = 64;
  vtr::exec::run(executor,
                 vtr::http::serve(*listener, executor, executor, requests, answers, bills, config,
                                  stats, connections, stop.token()),
                 ring);
}
