// The connection's peer given to a handler that asks for it (vtr/http/peer.hpp), over HTTP/2: a
// buffered, an awaited and a pulling handler callable as h(rq, rs, peer) get the remote end's
// address when the connection's stream has peer_endpoint(), and are called as h(rq, rs) over one
// without it. Over simulated streams (adapter_fixture.hpp).
#include "adapter_fixture.hpp"
#include <coroutine>
#include <string>
#include <vtr/http/peer.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// A simulated stream whose remote end is `peer`.
struct peer_known : sim::legacy::stream {
  peer_known(sim::legacy::stream s, io::ipv6_endpoint at) noexcept
      : sim::legacy::stream(std::move(s)), peer(at) {}
  io::ipv6_endpoint peer;
  [[nodiscard]] io::ipv6_endpoint peer_endpoint() const noexcept { return peer; }
};

void write_peer(http2::response& rs, const io::ipv6_address* peer) {
  if (peer == nullptr) {
    rs.write("no peer");
    return;
  }
  char text[46];
  rs.write("peer ");
  rs.write({text, io::format(*peer, text)});
}

// Writes the peer it was given ("peer <address>"), or "no peer".
struct peer_echo {
  void operator()(const http::request&, http2::response& rs) { write_peer(rs, nullptr); }
  void operator()(const http::request&, http2::response& rs, const io::ipv6_address& peer) {
    write_peer(rs, &peer);
  }
};

// As peer_echo, awaited: its awaitable is ready at once.
struct peer_echo_awaited {
  struct done {
    bool await_ready() noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    void await_resume() noexcept {}
  };
  done operator()(const http::request&, http2::response& rs) {
    write_peer(rs, nullptr);
    return {};
  }
  done operator()(const http::request&, http2::response& rs, const io::ipv6_address& peer) {
    write_peer(rs, &peer);
    return {};
  }
};

// As peer_echo_awaited, pulling its body (http::pulling_handler): called at the request's
// HEADERS, on the stream's pulled path.
struct peer_echo_pulling : peer_echo_awaited {
  static constexpr bool pulls_body = true;
};
static_assert(http::pulling_handler<peer_echo_pulling>);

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

const io::ipv6_endpoint v6_peer{io::ipv6_address::from_groups(0xfd00, 0x76, 0x74, 0, 0, 0, 0, 9),
                                40000};

// The body of one GET on a connection served over `server`.
template <class F, class S>
std::string get_body(F& f, S server, sim::legacy::stream& client) {
  f.ex.spawn(http2::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg,
                                     f.sstats, f.stop.token()));
  client_t c(client, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "a", .path = "/"}};
  slot answer;
  http2::client_response rs[] = {answer.r};
  bool ok = false;
  if (!f.run(exchange(c, rq, rs, &ok)) || !ok)
    return "(no answer)";
  answer.r.body_size = rs[0].body_size;
  std::string body = answer.text();
  (void)f.run(close(c));
  return body;
}

} // namespace

TEST_CASE("h2: a buffered handler that asks for the peer gets its address") {
  fixture_t<peer_echo> f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  CHECK_EQ(get_body(f, peer_known(std::move(server), v6_peer), client),
           std::string("peer fd00:76:74::9"));
}

TEST_CASE("h2: an awaited handler that asks for the peer gets its address") {
  fixture_t<peer_echo_awaited> f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  CHECK_EQ(get_body(f, peer_known(std::move(server), v6_peer), client),
           std::string("peer fd00:76:74::9"));
}

TEST_CASE("h2: a pulling handler that asks for the peer gets its address") {
  fixture_t<peer_echo_pulling> f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  CHECK_EQ(get_body(f, peer_known(std::move(server), v6_peer), client),
           std::string("peer fd00:76:74::9"));
}

TEST_CASE("h2: a streaming handler that asks for the peer gets its address, and is called "
          "without it over a stream that does not know it") {
  {
    fixture_t<peer_streamer> f;
    auto [client, server] = sim::legacy::make_stream_pair(f.b);
    CHECK_EQ(get_body(f, peer_known(std::move(server), v6_peer), client),
             std::string("peer fd00:76:74::9"));
  }
  fixture_t<peer_streamer> f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  CHECK_EQ(get_body(f, std::move(server), client), std::string("no peer"));
}

TEST_CASE("h2: over a stream that does not know its peer the handler is called without it") {
  fixture_t<peer_echo> f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  CHECK_EQ(get_body(f, std::move(server), client), std::string("no peer"));
}
