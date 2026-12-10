// The simulated twin of reverse-proxy (C-I1, C-I2): proxy_app's handler, origin and self
// test on three native-stack hosts in the simulator (origin, proxy, client), fixed seeds:
// the self test on a clean link and under loss and reordering, and the smuggling and
// splitting regressions end to end (refused at the proxy, nothing reaching the origin).
#include "proxy_app.hpp"
#include "sim_network.hpp"

#include <cstring>
#include <string>
#include <vtr/io/stream_util.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

using network = net::testing::basic_sim_network<1024>;
constexpr std::uint16_t origin_port = 8080, proxy_port = 80;

struct net_connector {
  using stream_type = net::tcp_stream;
  net::stack* st;
  auto operator()(io::ipv4_endpoint to) const { return st->tcp_connect(to); }
};
using proxy_t = proxy_app::proxy_handler<net_connector, exec::executor>;

// Sends `text` raw on a new connection to `to` and reads until the peer closes.
task<void> raw(net::stack& st, buffer_pool& pool, io::ipv4_endpoint to, std::string text,
               std::string* reply, bool* done) {
  auto s = co_await st.tcp_connect(to);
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

// Three hosts: the origin (10.0.0.1), the proxy (.2) and a client (.3).
struct twin {
  explicit twin(std::uint64_t seed, sim::link_config link = {}) : n(seed, link) {
    n.tcp_rx_buffer = n.tcp_tx_buffer = 65536;
    origin_host = &n.add_host(1);
    proxy_host = &n.add_host(2);
    client_host = &n.add_host(3);
    origin_state.cfg.limits.max_body = 1 << 20;
    proxy_state.cfg.limits.max_body = 1 << 20;
    proxy.cfg.body_timeout = time::seconds(300);
    auto ol = origin_host->net.tcp_listen(origin_port);
    auto pl = proxy_host->net.tcp_listen(proxy_port);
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
  std::optional<net::tcp_listener> origin_l, proxy_l;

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
