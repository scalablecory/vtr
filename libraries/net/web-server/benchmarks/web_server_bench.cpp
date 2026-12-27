// web::serve on the loopback interface with a page of four bytes, asked by clients of the same
// program and thread, so each number holds both ends and the system between them: over one
// connection that stays, over eight at once, and over a new one for each request.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

namespace {

std::string_view page() { return "off\n"; }
struct page_api : web::routes<web::get<"/porch", page>> {};

constexpr std::string_view asked = "GET /porch HTTP/1.1\r\nHost: localhost\r\n\r\n";

// The port that the server's line names: "serving on http://127.0.0.1:PORT/porch".
std::uint16_t port_in(std::string_view line) {
  unsigned port = 0;
  for (const char c : line.substr(line.rfind(':') + 1)) {
    if (c < '0' || c > '9')
      break;
    port = port * 10 + static_cast<unsigned>(c - '0');
  }
  return static_cast<std::uint16_t>(port);
}

// Asks `times` times over one connection, at most as often as the server answers on one
// (http::server_config's max_requests_per_connection). An answer comes whole over this interface.
constexpr std::uint64_t most_on_one = 1000;
task<void> asks_on_one(net::system_network& net, std::uint16_t port, std::uint64_t times) {
  auto stream = co_await net.connect({web::detail::loopback, port});
  std::string text(asked);
  std::byte heard[1024];
  for (std::uint64_t i = 0; i < times; ++i) {
    auto out = lease::borrow(std::as_writable_bytes(std::span(text)));
    out.set_region(0, static_cast<std::uint32_t>(text.size()));
    const auto sent = co_await io::write_all(*stream, std::move(out), {}, io::write_option::flush);
    const auto got = co_await stream->read(lease::borrow(heard));
    const std::string_view said(reinterpret_cast<const char*>(heard), got.status.value_or(0));
    if (!sent.status || !said.starts_with("HTTP/1.1 200 ") || !said.ends_with("off\n"))
      panic("another answer");
  }
}
task<void> asks(net::system_network& net, std::uint16_t port, std::uint64_t times) {
  for (; times > most_on_one; times -= most_on_one)
    co_await asks_on_one(net, port, most_on_one);
  co_await asks_on_one(net, port, times);
}

enum class over { one_kept, eight_kept, fresh };

task<void> all_ask(net::system_network& net, const std::uint16_t& port, std::uint64_t times,
                   over how, io::cancel_source& stop) {
  while (port == 0) // the server says it before it waits for anything
    co_await net.loop().sleep_for(time::milliseconds(1));
  if (how == over::one_kept) {
    co_await asks(net, port, times);
  } else if (how == over::eight_kept) {
    const std::uint64_t each = times / 8, rest = times - 7 * each;
    co_await when_all(asks(net, port, each), asks(net, port, each), asks(net, port, each),
                      asks(net, port, each), asks(net, port, each), asks(net, port, each),
                      asks(net, port, each), asks(net, port, rest));
  } else {
    for (std::uint64_t i = 0; i < times; ++i)
      co_await asks(net, port, 1);
  }
  stop.request_cancel();
}

struct hears {
  std::uint16_t* port;
  void operator()(std::string_view line) const noexcept {
    if (line.starts_with("serving on "))
      *port = port_in(line);
  }
};

task<void> serves(net::system_network& net, std::uint64_t times, over how) {
  std::uint16_t port = 0;
  io::cancel_source stop;
  co_await when_all(web::serve<page_api>(net, web::port{0}, web::tells{hears{&port}}, stop.token()),
                    all_ask(net, port, times, how, stop));
}

} // namespace

BENCHMARK("web server: a request over a kept connection, both ends", n) {
  net::run([&](auto& net) { return serves(net, n, over::one_kept); });
}
BENCHMARK("web server: a request over one of eight connections, both ends", n) {
  net::run([&](auto& net) { return serves(net, n, over::eight_kept); });
}
BENCHMARK("web server: a request over a new connection, both ends", n) {
  net::run([&](auto& net) { return serves(net, n, over::fresh); });
}

VTR_BENCH_MAIN
