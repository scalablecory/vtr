// A small page from a server of this program on the loopback interface, over the connection that
// was kept and over a new one, plain and secure. The server's half is in each number too.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/tls/testing/test_credentials.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;

namespace {

using stream_type = net::system_network::stream_type;

constexpr io::ipv6_address here = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
constexpr std::string_view page = "HTTP/1.1 200 OK\r\nContent-Length: 12\r\n\r\n21.5 degrees";

struct plain_end {
  stream_type stream;
  std::byte heard[2048];
  task<bool> hears(io::cancel_token stop) {
    const auto got = co_await stream.read(lease::borrow(heard), stop);
    co_return got.status && *got.status != 0;
  }
  task<void> says(std::string& text) {
    auto out = lease::borrow(std::as_writable_bytes(std::span(text)));
    out.set_region(0, static_cast<std::uint32_t>(text.size()));
    (void)co_await io::write_all(stream, std::move(out), {}, io::write_option::flush);
  }
};

// Answers each request, which comes whole over this interface.
task<void> serve(stream_type stream, io::cancel_token stop) {
  plain_end peer{std::move(stream), {}};
  std::string text(page);
  try {
    for (bool there = co_await peer.hears(stop); there; there = co_await peer.hears(stop))
      co_await peer.says(text);
  } catch (const failure&) { // the client hung up
  }
  // By a reset, once the client has closed: else each connection keeps one of the computer's
  // ports for a minute (Linux) or two (Windows), and there are thousands.
  peer.stream.abort();
}
task<void> serve_securely(net::system_network& net, stream_type stream, tls::testing::identity who,
                          io::cancel_token stop) {
  tls::testing::secure_peer peer(net, std::move(stream), who);
  try {
    const bool shaken = co_await peer.greet(stop);
    for (bool there = shaken; there;) {
      const std::string asked = co_await peer.hear(stop);
      there = !asked.empty();
      if (there)
        co_await peer.say(page);
    }
  } catch (const failure&) { // the client hung up
  }
  peer.stream().abort(); // as above
  co_await peer.quiet();
}
task<void> open(net::system_network& net, net::system_network::listener_type& door,
                const tls::testing::test_credentials* who, io::cancel_token stop) {
  while (true) {
    auto stream = co_await door.accept(stop);
    if (!stream)
      co_return;
    net.loop().spawn(who != nullptr ? serve_securely(net, std::move(*stream), who->who(), stop)
                                    : serve(std::move(*stream), stop));
  }
}

enum class over { http, https };
enum class connections { kept, fresh };

task<void> gets(net::system_network& net, std::uint64_t times, over how, connections which) {
  tls::testing::test_credentials theirs;
  auto door = net.listen({here, 0});
  io::cancel_source end;
  net.loop().spawn(open(net, door, how == over::https ? &theirs : nullptr, end.token()));
  net::testing::made_up_names names(net.loop(), {{"server.test", here}});
  const std::string address =
      (how == over::https ? "https://server.test:" : "http://server.test:") +
      std::to_string(door.local_endpoint().port()) + "/";
  web::client web(net, names,
                  {.authorities = theirs.authorities(),
                   .clock = theirs.clock,
                   .keep_for = time::seconds(which == connections::kept ? 90 : 0)});
  for (std::uint64_t i = 0; i < times; ++i) {
    auto answer = co_await web.get(address);
    const auto text = co_await answer.text();
    if (text != "21.5 degrees")
      panic("another page");
  }
  end.request_cancel();
  co_await net.loop().sleep_for(time::milliseconds(20));
}

} // namespace

BENCHMARK("web client: a page over the connection that was kept", n) {
  net::run([&](auto& net) { return gets(net, n, over::http, connections::kept); });
}
BENCHMARK("web client: a page over a new connection", n) {
  net::run([&](auto& net) { return gets(net, n, over::http, connections::fresh); });
}
BENCHMARK("web client: a page over https, over the connection that was kept", n) {
  net::run([&](auto& net) { return gets(net, n, over::https, connections::kept); });
}
BENCHMARK("web client: a page over https, over a new connection", n) {
  net::run([&](auto& net) { return gets(net, n, over::https, connections::fresh); });
}

VTR_BENCH_MAIN
