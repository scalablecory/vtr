// Asks a weather station on the local network for its reading and its log, on one
// connection, reading the log in pieces as it comes. Usage: http_fetch PORT [PORT...]: one
// station on 127.0.0.1 at each port, asked in turn.
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/client.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

namespace http = vtr::http;
using station_client = http::client<vtr::uring::legacy::tcp_stream, vtr::exec::executor>;

// guide: ask
// One GET on `client`: prints the status and the body's size, and the body itself when it
// is short. False when the connection cannot carry another request.
vtr::task<bool> get(station_client& client, vtr::alloc::arena& heads, std::string_view path) {
  // Nothing is sent yet. False: a bad method, target or host, or a client not ready for
  // another request.
  if (!client.begin("GET", path, "station.local")) {
    std::println("  {}: cannot start the request", path);
    co_return false;
  }
  if (!co_await client.finish()) { // the head goes out: GET has no body
    std::println("  {}: the request did not go out", path);
    co_return false;
  }
  auto head = co_await client.receive(heads);
  if (!head) {
    std::println("  {}: no answer ({})", path, vtr::to_string(head.error()));
    co_return false;
  }
  std::string text;
  std::uint64_t size = 0;
  for (;;) {
    auto piece = co_await client.read(); // borrowed until the next read
    if (!piece) {
      std::println("  {}: {} cut off after {} bytes ({})", path, (*head)->status, size,
                   vtr::to_string(piece.error()));
      co_return false;
    }
    if (piece->empty())
      break;
    size += piece->size();
    if (size <= 64)
      text.append(reinterpret_cast<const char*>(piece->data()), piece->size());
  }
  std::println("  {}: {}, {} bytes{}{}", path, (*head)->status, size, size <= 64 ? ": " : "",
               size <= 64 ? std::string_view(text).substr(0, text.find('\n')) : "");
  co_return client.reusable();
}
// guide: end

vtr::task<void> ask(vtr::uring::ring& ring, vtr::exec::executor& executor,
                    vtr::buffer_pool& buffers, std::uint16_t port) {
  std::println("station at port {}:", port);
  vtr::io::cancel_source give_up; // a station that drops the connection's first packet
  const vtr::exec::executor::deadline connecting(executor, give_up,
                                                 executor.now() + vtr::time::seconds(2));
  auto stream = co_await vtr::uring::legacy::connect(
      ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port}, give_up.token());
  if (!stream) {
    std::println("  cannot connect ({})", vtr::to_string(stream.error()));
    co_return;
  }
  // guide: client
  http::client_config config;
  config.head_timeout = vtr::time::seconds(2);  // a station answers at once, or not at all
  config.read_timeout = vtr::time::seconds(2);  // each read
  config.body_timeout = vtr::time::seconds(20); // the whole body; unbounded unless set
  http::client_stats stats;
  station_client client(*stream, executor, buffers, config, stats);
  vtr::alloc::page_supply memory; // pages for the response heads
  vtr::alloc::arena heads{memory};
  if (co_await get(client, heads, "/reading")) {
    heads.release(); // the first head is done with
    co_await get(client, heads, "/log");
  }
  // guide: end
  if (stats.timeouts)
    std::println("  no answer within 2 s");
  stream->close();
}

vtr::task<void> ask_all(vtr::uring::ring& ring, vtr::exec::executor& executor,
                        vtr::buffer_pool& buffers, std::span<char*> ports) {
  for (char* text : ports) {
    std::uint16_t port = 0;
    const char* end = text + std::strlen(text);
    const auto [last, ec] = std::from_chars(text, end, port);
    if (ec != std::errc{} || last != end) { // all digits, and in range
      std::println("{} is no port", text);
      continue;
    }
    co_await ask(ring, executor, buffers, port);
  }
}

int main(int argc, char** argv) {
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{16384}; // a request's, and the answer's as it comes
  vtr::exec::run(executor, ask_all(ring, executor, buffers, std::span(argv + 1, argc - 1)), ring);
}
