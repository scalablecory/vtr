// The connection's peer given to a handler that asks for it (vtr/http/peer.hpp): over a
// stream with peer_endpoint(), a handler callable as h(rq, rs, peer) gets the remote
// end's address, an IPv4 one mapped; over a stream without it, and for a handler that
// does not ask, the call is h(rq, rs). Buffered and awaited handlers alike, over
// simulated streams.
#include "http_fixture.hpp"
#include <string>
#include <vtr/http/peer.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// A simulated stream whose remote end is `peer`.
template <class Endpoint>
struct peer_known : sim::legacy::stream {
  explicit peer_known(sim::legacy::stream s, Endpoint at) noexcept
      : sim::legacy::stream(std::move(s)), peer(at) {}
  Endpoint peer;
  [[nodiscard]] Endpoint peer_endpoint() const noexcept { return peer; }
};

// Writes the peer it was given ("peer <address>"), or "no peer" when called without one.
struct peer_echo {
  void operator()(const http::request&, http::response& rs) { rs.write("no peer"); }
  void operator()(const http::request&, http::response& rs, const io::ipv6_address& peer) {
    char text[46];
    rs.write("peer ");
    rs.write({text, io::format(peer, text)});
  }
};

// As peer_echo, awaited: the call returns an awaitable that is ready at once.
struct peer_echo_awaited {
  struct done {
    bool await_ready() noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    void await_resume() noexcept {}
  };
  done operator()(const http::request& rq, http::response& rs) {
    peer_echo{}(rq, rs);
    return {};
  }
  done operator()(const http::request& rq, http::response& rs, const io::ipv6_address& peer) {
    peer_echo{}(rq, rs, peer);
    return {};
  }
};

// The streaming kind: streams the peer it was given ("peer <address>"), or "no peer".
struct peer_streamer {
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    (void)co_await out.write("no peer");
    (void)co_await out.finish();
  }
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out, io::ipv6_address peer) {
    char text[46];
    const std::string line = "peer " + std::string(text, io::format(peer, text));
    (void)co_await out.write(line);
    (void)co_await out.finish();
  }
};

// The reply to one GET over a stream made by `wrap` from the server's end.
template <class F, class Wrap>
task<void> get_over(F& f, Wrap wrap, std::string* reply) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(wrap(std::move(server)), f.ex, f.conn_pool, f.resp_pool, f.h,
                                    f.cfg, f.stats, f.stop.token()));
  co_await send_text(client, f.client_pool.try_acquire(),
                     "GET / HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n");
  co_await read_all(f, client, reply);
}

auto v4_peer = [](sim::legacy::stream s) {
  return peer_known<io::ipv4_endpoint>(std::move(s),
                                       {io::ipv4_address::from_octets(10, 0, 0, 9), 40000});
};
auto v6_peer = [](sim::legacy::stream s) {
  return peer_known<io::ipv6_endpoint>(
      std::move(s), {io::ipv6_address::from_groups(0xfd00, 0x76, 0x74, 0, 0, 0, 0, 0x9), 40000});
};
auto no_peer = [](sim::legacy::stream s) { return s; };

} // namespace

TEST_CASE("http: a handler that asks for the peer gets an IPv4 peer's address mapped") {
  fixture_t<peer_echo> f;
  std::string reply;
  REQUIRE(f.run(get_over(f, v4_peer, &reply)));
  CHECK(reply.ends_with("\r\n\r\npeer ::ffff:10.0.0.9"));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 1u); // one call, one response
}

TEST_CASE("http: a handler that asks for the peer gets an IPv6 peer's address") {
  fixture_t<peer_echo> f;
  std::string reply;
  REQUIRE(f.run(get_over(f, v6_peer, &reply)));
  CHECK(reply.ends_with("\r\n\r\npeer fd00:76:74::9"));
}

TEST_CASE("http: an awaited handler that asks for the peer gets it") {
  fixture_t<peer_echo_awaited> f;
  std::string reply;
  REQUIRE(f.run(get_over(f, v4_peer, &reply)));
  CHECK(reply.ends_with("\r\n\r\npeer ::ffff:10.0.0.9"));
}

TEST_CASE("http: a streaming handler that asks for the peer gets it, and is called without it "
          "over a stream that does not know it") {
  {
    fixture_t<peer_streamer> f;
    std::string reply;
    REQUIRE(f.run(get_over(f, v4_peer, &reply)));
    CHECK(reply.find("peer ::ffff:10.0.0.9") != std::string::npos);
  }
  fixture_t<peer_streamer> f;
  std::string reply;
  REQUIRE(f.run(get_over(f, no_peer, &reply)));
  CHECK(reply.find("no peer") != std::string::npos);
  CHECK(reply.find("peer ::") == std::string::npos);
}

TEST_CASE("http: over a stream that does not know its peer the handler is called without it") {
  fixture_t<peer_echo> f;
  std::string reply;
  REQUIRE(f.run(get_over(f, no_peer, &reply)));
  CHECK(reply.ends_with("\r\n\r\nno peer"));
}

TEST_CASE("http: a handler that does not ask for the peer is called as before") {
  static_assert(!http::peer_handler<echo_handler, http::response>);
  static_assert(http::peer_handler<peer_echo, http::response>);
  fixture f;
  std::string reply;
  REQUIRE(f.run(get_over(f, v4_peer, &reply)));
  CHECK(reply.ends_with("\r\n\r\nGET / 0 "));
}
