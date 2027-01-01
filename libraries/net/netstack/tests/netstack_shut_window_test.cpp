// netstack_test: a connection whose one direction stands still behind a shut window goes on in
// the other (RFC 9293 3.10.7.4): a server answers while it leaves a long upload unread.
#include "netstack_test.hpp"

namespace {

constexpr std::size_t upload = 26'000, answer = 18'000; // the first is thrice a window

// Sends `all` bytes, `piece` in each `gap`.
task<void> sends(sim_network& n, net::tcp_stream& to, std::size_t all, std::uint32_t piece,
                 duration gap) {
  std::byte bytes[1000] = {};
  VTR_ASSERT(piece <= sizeof bytes);
  for (std::size_t at = 0; at < all; at += piece) {
    for (std::uint32_t done = 0; done < piece;) {
      lease rest = lease::borrow(bytes);
      rest.set_region(0, piece - done);
      auto c = co_await to.write(std::move(rest));
      done += static_cast<std::uint32_t>(*c.status);
    }
    if (gap != duration{})
      (void)co_await n.ex.sleep_for(gap);
  }
}

// Reads `all` bytes after a pause; `at`: when it has them.
task<void> reads(sim_network& n, net::tcp_stream& from, std::size_t all, duration pause,
                 instant* at) {
  std::byte room[2048];
  (void)co_await n.ex.sleep_for(pause);
  for (std::size_t got = 0; got < all;)
    got += *(co_await from.read(lease::borrow(room))).status;
  *at = n.w.now();
}

task<void> accepts(net::tcp_listener& at, net::tcp_stream* out) {
  *out = std::move(*co_await at.accept());
}
task<void> connects(net::stack& from, net::tcp_stream* out) {
  *out = std::move(*co_await from.tcp_connect({addr(2), 80}));
}
task<void> connected(sim_network& n, net::tcp_listener& at, net::tcp_stream* near,
                     net::tcp_stream* far) {
  co_await when_all(accepts(at, far), connects(n.hosts[0]->net, near));
}

task<void> both_ways(sim_network& n, net::tcp_stream& client, net::tcp_stream& server,
                     duration pause, instant* uploaded, instant* answered) {
  co_await when_all(sends(n, client, upload, 1000, {}), reads(n, server, upload, pause, uploaded),
                    sends(n, server, answer, 300, seconds(1)),
                    reads(n, client, answer, {}, answered));
}

} // namespace

TEST_CASE("netstack: an answer arrives as it is written while the upload before it stays unread") {
  for (const int pause : {10, 60, 600}) {
    sim_network n(7, {.latency = milliseconds(2)});
    n.add_host(1);
    n.add_host(2);
    auto listener = n.hosts[1]->net.tcp_listen(80);
    net::tcp_stream client, server;
    REQUIRE(n.run(connected(n, listener, &client, &server)));
    instant uploaded{}, answered{};
    REQUIRE(
        n.run(both_ways(n, client, server, seconds(pause), &uploaded, &answered), seconds(4000)));
    CHECK(uploaded - instant{} >= seconds(pause)); // the window was shut until then
    // 60 pieces, the last one 59 s after the first.
    CHECK(answered - instant{} >= seconds(59));
    CHECK(answered - instant{} < milliseconds(59'100));
  }
}
