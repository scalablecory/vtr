// The simulated twin of reverse-proxy (C-I1, C-I2): proxy_app's handler, origin and self
// test on three native-stack hosts in the simulator (origin, proxy, client), fixed seeds:
// the self test on a clean link and under loss and reordering, and the smuggling and
// splitting regressions end to end (refused at the proxy, nothing reaching the origin).
#include "proxy_app.hpp"

#include <vtr/net/testing/sim_network.hpp>

#include <cstring>
#include <string>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

using network = net::testing::sim_network;
constexpr std::uint16_t origin_port = 8080, proxy_port = 80;

struct net_connector {
  using stream_type = net::legacy::tcp_stream;
  net::stack* st;
  auto operator()(io::ipv4_endpoint to, io::cancel_token t = {}) const {
    return net::legacy::tcp_connect(*st, to, t);
  }
};
using proxy_t = proxy_app::proxy_handler<net_connector, exec::executor>;

// Sends `text` raw on a new connection to `to` and reads until the peer closes.
task<void> raw(net::stack& st, buffer_pool& pool, io::ipv4_endpoint to, std::string text,
               std::string* reply, bool* done) {
  auto s = co_await net::legacy::tcp_connect(st, to);
  if (s) {
    auto l = pool.try_acquire();
    std::memcpy(l.spare().data(), text.data(), text.size());
    l.commit(static_cast<std::uint32_t>(text.size()));
    auto w = co_await io::write_all(*s, std::move(l));
    while (w.status) {
      auto r = co_await s->read(pool.try_acquire());
      if (!r.status || *r.status == 0)
        break;
      reply->append(reinterpret_cast<const char*>(r.buffer.bytes().data()), r.buffer.size());
    }
    s->close();
  }
  *done = true;
}

// An origin that answers one request with `reply`, whatever it was, then closes.
task<void> raw_origin(net::legacy::tcp_listener& l, buffer_pool& pool, std::string reply) {
  auto s = co_await l.accept();
  if (!s)
    co_return;
  (void)co_await s->read(pool.try_acquire());
  auto out = pool.try_acquire();
  std::memcpy(out.spare().data(), reply.data(), reply.size());
  out.commit(static_cast<std::uint32_t>(reply.size()));
  (void)co_await io::write_all(*s, std::move(out));
  s->close();
}

// An origin that answers one request with `reply` and keeps its side open until the
// proxy closes the connection; *closed then says it did.
task<void> raw_origin_until_closed(net::legacy::tcp_listener& l, buffer_pool& pool,
                                   std::string reply, bool* closed) {
  auto s = co_await l.accept();
  if (!s)
    co_return;
  (void)co_await s->read(pool.try_acquire());
  auto out = pool.try_acquire();
  std::memcpy(out.spare().data(), reply.data(), reply.size());
  out.commit(static_cast<std::uint32_t>(reply.size()));
  (void)co_await io::write_all(*s, std::move(out));
  for (;;) {
    auto r = co_await s->read(pool.try_acquire());
    if (!r.status || *r.status == 0)
      break;
  }
  *closed = true;
  s->close();
}

// Three hosts: the origin (10.0.0.1), the proxy (.2) and a client (.3).
struct twin {
  explicit twin(std::uint64_t seed, sim::link_config link = {}) : n(seed, link) {
    n.tcp_largest_window = n.tcp_tx_buffer = 65536;
    origin_host = &n.add_host(1);
    proxy_host = &n.add_host(2);
    client_host = &n.add_host(3);
    origin_state.cfg.limits.max_body = 1 << 20;
    proxy_state.cfg.limits.max_body = 1 << 20;
    proxy.cfg.body_timeout = time::seconds(300);
    auto ol = net::legacy::tcp_listen(origin_host->net, origin_port);
    auto pl = net::legacy::tcp_listen(proxy_host->net, proxy_port);
    REQUIRE(ol.has_value());
    REQUIRE(pl.has_value());
    origin_l.emplace(std::move(*ol));
    proxy_l.emplace(std::move(*pl));
    n.ex.spawn(http::serve(*origin_l, n.ex, n.ex, conn_pool, resp_pool, origin, origin_state.cfg,
                           origin_state.stats, 8, stop.token()));
    n.ex.spawn(http::serve(*proxy_l, n.ex, n.ex, conn_pool, resp_pool, proxy, proxy_state.cfg,
                           proxy_state.stats, 8, stop.token()));
  }
  ~twin() {
    stop.request_cancel();
    (void)n.run_until([this] { return n.ex.stats().live_tasks == 0; }, time::seconds(120));
  }
  const io::ipv4_endpoint proxy_ep{net::testing::addr(2), proxy_port};
  // The pools and handlers outlive the network, whose stacks hold leases until they go.
  fixed_buffer_pool<16384, 32> conn_pool, client_pool;
  fixed_buffer_pool<4096, 32> resp_pool;
  proxy_app::origin_handler origin;
  proxy_app::server_state origin_state, proxy_state;
  proxy_t proxy{
      net_connector{nullptr}, nullptr, &client_pool, {net::testing::addr(1), origin_port}};
  io::cancel_source stop;
  network n;
  net::testing::sim_host* origin_host = nullptr;
  net::testing::sim_host* proxy_host = nullptr;
  net::testing::sim_host* client_host = nullptr;
  std::optional<net::legacy::tcp_listener> origin_l, proxy_l;

  int self_test() {
    proxy.connect.st = &proxy_host->net;
    proxy.ex = &n.ex;
    int result = 2;
    REQUIRE(n.run(proxy_app::self_test(net_connector{&client_host->net}, n.ex, client_pool,
                                       proxy_ep, proxy, &result),
                  time::seconds(3600)));
    return result;
  }
  std::string send_raw(std::string text) {
    proxy.connect.st = &proxy_host->net;
    proxy.ex = &n.ex;
    std::string reply;
    bool done = false;
    REQUIRE(n.run(raw(client_host->net, client_pool, proxy_ep, std::move(text), &reply, &done),
                  time::seconds(600)));
    REQUIRE(done);
    return reply;
  }
};

} // namespace

TEST_CASE("proxy-sim: the self test passes through the proxy over the native stack") {
  twin t(1);
  CHECK_EQ(t.self_test(), 0);
  CHECK_EQ(t.origin.requests, 5u);
}

// Loss, duplication and reordering on every link: the 100 KB upload and the 200 KB
// download cross two TCP connections each way.
TEST_CASE("proxy-sim: the self test passes under loss, duplication and reordering") {
  for (std::uint64_t seed = 1; seed <= 4; ++seed) {
    sim::link_config link;
    link.loss = 0.02;
    link.duplicate = 0.02;
    link.jitter = time::microseconds(300);
    twin t(300 + seed, link);
    const int r = t.self_test();
    std::printf("seed %llu: self test %d, %llu pieces forwarded\n",
                static_cast<unsigned long long>(seed), r,
                static_cast<unsigned long long>(t.proxy.forwarded_pieces));
    CHECK_EQ(r, 0);
  }
}

// Content-Length with Transfer-Encoding: the proxy answers 400 and closes; neither request
// reaches the origin (a desync would deliver /smuggled there).
TEST_CASE("proxy-sim: a smuggling attempt is refused at the proxy, end to end") {
  twin t(2);
  const std::string reply = t.send_raw(
      "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 6\r\nTransfer-Encoding: chunked\r\n\r\n"
      "0\r\n\r\nGET /smuggled HTTP/1.1\r\nHost: a\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 400 Bad Request\r\n"));
  CHECK(reply.find("smuggled") == std::string::npos);
  CHECK_EQ(t.origin.requests, 0u);
  CHECK_EQ(t.proxy_state.stats.bad_requests, 1u);
}

// A bare CR in a field value (a header-injection attempt): refused at the proxy, so no
// injected field is forwarded to the origin.
TEST_CASE("proxy-sim: a field value with a bare CR is refused at the proxy, end to end") {
  twin t(3);
  const std::string reply =
      t.send_raw("GET /fields HTTP/1.1\r\nHost: a\r\nX-A: one\rInjected: yes\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 400 Bad Request\r\n"));
  CHECK_EQ(t.origin.requests, 0u);
}

// The failure paths (M3 review M3N-9), each answered 502 and closed.
TEST_CASE("proxy-sim: an upstream that refuses the connection gets 502") {
  twin t(4);
  t.proxy.upstream = {net::testing::addr(1), 9}; // nothing listens: a reset
  const std::string reply = t.send_raw("GET /hello HTTP/1.1\r\nHost: a\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 502 "));
  CHECK(reply.find("upstream unreachable") != std::string::npos);
  CHECK_EQ(t.proxy.connect_timeouts, 0u);
}

// M3N-5: an upstream that never answers is given up at connect_timeout, not after every
// SYN retry.
TEST_CASE("proxy-sim: an upstream that never answers is given up at connect_timeout") {
  twin t(5);
  t.proxy.upstream = {net::testing::addr(9), origin_port}; // no such host
  t.proxy.connect_timeout = time::milliseconds(500);
  const time::instant before = t.n.ex.now();
  const std::string reply = t.send_raw("GET /hello HTTP/1.1\r\nHost: a\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 502 "));
  CHECK_EQ(t.proxy.connect_timeouts, 1u);
  CHECK(t.n.ex.now() - before < time::seconds(5));
}

// M3N-3: an upstream 101 is not forwarded as the final response.
TEST_CASE("proxy-sim: an upstream that switches protocols gets 502") {
  twin t(6);
  auto l = net::legacy::tcp_listen(t.origin_host->net, 8081);
  REQUIRE(l.has_value());
  t.n.ex.spawn(raw_origin(*l, t.client_pool,
                          "HTTP/1.1 101 Switching Protocols\r\nUpgrade: x\r\n"
                          "Connection: Upgrade\r\n\r\n"));
  t.proxy.upstream = {net::testing::addr(1), 8081};
  const std::string reply = t.send_raw("GET /hello HTTP/1.1\r\nHost: a\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 502 "));
  CHECK(reply.find("switched protocols") != std::string::npos);
}

// M3N-8: a field the request's Connection names is hop-by-hop (RFC 9110 7.6.1): not
// forwarded. The control request shows the origin would have seen it.
TEST_CASE("proxy-sim: a field named in Connection is not forwarded") {
  twin t(7);
  (void)t.send_raw("GET /hello HTTP/1.1\r\nHost: a\r\nConnection: close\r\nX-Hop: 1\r\n\r\n");
  CHECK_EQ(t.origin.hop_fields_seen, 1u);
  const std::string reply =
      t.send_raw("GET /hello HTTP/1.1\r\nHost: a\r\nConnection: close, X-Hop\r\nX-Hop: 1\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 200 "));
  CHECK_EQ(t.origin.requests, 2u);
  CHECK_EQ(t.origin.hop_fields_seen, 1u);
}

// M3N-8, the response side: fields the upstream's Connection names (Content-Type among
// them) are dropped; the other end-to-end fields go on.
TEST_CASE("proxy-sim: a field named in the upstream's Connection is not forwarded") {
  twin t(8);
  auto l = net::legacy::tcp_listen(t.origin_host->net, 8081);
  REQUIRE(l.has_value());
  t.n.ex.spawn(raw_origin(*l, t.client_pool,
                          "HTTP/1.1 200 OK\r\nConnection: X-Secret, content-type\r\n"
                          "X-Secret: s\r\nContent-Type: text/x-secret\r\nX-Keep: k\r\n"
                          "Content-Length: 2\r\n\r\nok"));
  t.proxy.upstream = {net::testing::addr(1), 8081};
  const std::string reply =
      t.send_raw("GET /hello HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 200 "));
  CHECK(reply.find("\r\nX-Keep: k\r\n") != std::string::npos);
  CHECK(reply.find("X-Secret") == std::string::npos);
  CHECK(reply.find("text/x-secret") == std::string::npos);
  CHECK(reply.ends_with("\r\n\r\nok"));
}

// A malformed upstream response: 502 to the client, and the upstream connection closed
// (not kept, not read as the next response).
TEST_CASE("proxy-sim: a malformed upstream response gets 502 and the upstream is closed") {
  twin t(9);
  auto l = net::legacy::tcp_listen(t.origin_host->net, 8081);
  REQUIRE(l.has_value());
  bool closed = false;
  t.n.ex.spawn(raw_origin_until_closed(*l, t.client_pool,
                                       "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n"
                                       "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
                                       &closed));
  t.proxy.upstream = {net::testing::addr(1), 8081};
  const std::string reply = t.send_raw("GET /hello HTTP/1.1\r\nHost: a\r\n\r\n");
  CHECK(reply.starts_with("HTTP/1.1 502 "));
  CHECK(reply.find("bad upstream response") != std::string::npos);
  REQUIRE(t.n.run_until([&] { return closed; }, time::seconds(60)));
  CHECK(closed);
}

// An upstream body cut short: the proxy's response to the client is cut short too, never
// complete-looking. Ten bytes stay in the response buffer with the head, so the client
// sees the connection close with no response; past a buffer's worth, it sees the head
// and a body shorter than the declared length.
TEST_CASE("proxy-sim: an upstream body cut short cuts the client's response short") {
  for (const std::size_t sent : {std::size_t{10}, std::size_t{12000}}) {
    twin t(10);
    auto l = net::legacy::tcp_listen(t.origin_host->net, 8081);
    REQUIRE(l.has_value());
    t.n.ex.spawn(
        raw_origin(*l, t.conn_pool,
                   "HTTP/1.1 200 OK\r\nContent-Length: 30000\r\n\r\n" + std::string(sent, 'b')));
    t.proxy.upstream = {net::testing::addr(1), 8081};
    const std::string reply = t.send_raw("GET /hello HTTP/1.1\r\nHost: a\r\n\r\n");
    if (sent == 10) {
      CHECK(reply.empty());
    } else {
      CHECK(reply.starts_with("HTTP/1.1 200 "));
      CHECK(reply.find("Content-Length: 30000\r\n") != std::string::npos);
      const auto body = reply.find("\r\n\r\n");
      REQUIRE(body != std::string::npos);
      CHECK(reply.size() - (body + 4) < 30000);
      CHECK(reply.size() - (body + 4) > 0);
    }
  }
}
