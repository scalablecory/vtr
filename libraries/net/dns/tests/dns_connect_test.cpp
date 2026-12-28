// dns::connector over the native stack on a simulated segment: a name resolved by the
// scripted server (vtr/dns/testing/server.hpp) and connected to, each way a connect by
// name can end, and the order and bound of its attempts; and the scripted server's
// rotating pool.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {

using resolver_type = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;
using connector_type =
    dns::connector<resolver_type, net::legacy::tcp_stream_source, exec::executor>;
using connection_type = dns::connection<connector_type::stream_type>;

// Host 1 serves DNS, host 2 asks, host 3 listens on port 80, host 4 has nothing on it;
// 10.0.0.9 is no host at all.
struct lab {
  lab() {
    sim.add_host(1);
    sim.add_host(2);
    sim.add_host(3);
    sim.add_host(4);
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    listener = sim.hosts[2]->net.tcp_listen(80);
    sockets.s = &sim.hosts[1]->net;
    streams = net::legacy::tcp_stream_source(net::tcp_stream_source{&sim.hosts[1]->net});
    const io::ipv4_endpoint server{addr(1), dns::server_port};
    resolver.set_servers(std::span(&server, 1));
  }
  ~lab() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  connection_type connect(const char* host, io::cancel_token token = {}) {
    connection_type out;
    REQUIRE(sim.run(run_connect(*this, host, token, &out), seconds(120)));
    return out;
  }
  static task<void> run_connect(lab& self, const char* host, io::cancel_token token,
                                connection_type* out) {
    *out = co_await self.connector.connect(host, 80, token);
  }

  net::testing::sim_network sim;
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<2048, 8> resolver_pool;
  std::optional<net::udp_socket> dns_socket;
  dns::testing::server_script script;
  net::tcp_listener listener;
  net::legacy::udp_socket_source sockets{net::udp_socket_source{nullptr}};
  net::legacy::tcp_stream_source streams;
  io::cancel_source stop;
  resolver_type resolver{sockets, sim.ex, resolver_pool, dns::config{.seed = random::key{7, 7}}};
  connector_type connector{resolver, streams, sim.ex};
};

task<void> status_of(auto& connector, const char* host, std::optional<dns::connect_status>* out) {
  const auto made = co_await connector.connect(host, 80, {});
  *out = made.status;
}

} // namespace

TEST_CASE("dns connect: a name with an address is connected to") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.stream.has_value());
  CHECK(c.peer == io::ipv4_endpoint{addr(3), 80});
  CHECK_EQ(c.attempts, 1u);
  CHECK_EQ(t.script.queries, 1u);
}

namespace {

// A watch of the attempts' waits (net::tcp_watch): the SYN-ACK's deadline as the time from
// when it was told, and the ends.
struct attempt_watch {
  sim::world* world = nullptr;
  std::vector<time::duration> left{};
  unsigned ends = 0;
  void waiting(const net::tcp_wait& wait) noexcept {
    if (wait.what == net::tcp_wait::on::syn_ack)
      left.push_back(wait.until - world->now());
  }
  void waited() noexcept { ++ends; }
};
task<void> connect_watched(connector_type& connector, attempt_watch& watch, int context,
                           connection_type* out) {
  *out = co_await connector.connect_watched("web.test", 80, {}, watch, context);
}

} // namespace

TEST_CASE("dns connect: a watched connect gives its attempt's connect the watch, told the "
          "SYN-ACK's wait until the initial RTO, and its end") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  attempt_watch watch{.world = &t.sim.w};
  connection_type c;
  REQUIRE(t.sim.run(connect_watched(t.connector, watch, 7, &c), seconds(120)));
  CHECK(c.status == dns::connect_status::connected);
  CHECK(watch.left == (std::vector<time::duration>{tcp::config{}.rto_initial}));
  CHECK_EQ(watch.ends, 1u);
}

TEST_CASE("dns connect: a name the server does not know is name_not_found, nothing connected") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  const auto c = t.connect("nowhere.test");
  CHECK(c.status == dns::connect_status::name_not_found);
  CHECK(!c.stream.has_value());
  CHECK_EQ(c.attempts, 0u);
  CHECK_EQ(t.connector.stats().lookup_failures, 1u);
}

TEST_CASE("dns connect: a host name that is not valid is name_not_found without a query") {
  lab t;
  const auto c = t.connect("bad..name");
  CHECK(c.status == dns::connect_status::name_not_found);
  CHECK_EQ(t.script.queries, 0u);
}

TEST_CASE("dns connect: an address as the host is connected to without a query") {
  lab t;
  const auto c = t.connect("10.0.0.3");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv4_endpoint{addr(3), 80});
  CHECK(t.connect("::1").status == dns::connect_status::name_not_found); // no IPv4 address
  CHECK_EQ(t.script.queries, 0u);
}

TEST_CASE("dns connect: a server that never answers is resolver_timeout") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  t.script.mode = dns::testing::server_script::reply::silent;
  const instant start = t.sim.ex.now();
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::resolver_timeout);
  CHECK_EQ(t.script.queries, 3u); // three rounds of one server: 2 s, 4 s and 4 s
  CHECK(t.sim.ex.now() - start >= seconds(10));
}

TEST_CASE("dns connect: SERVFAIL or a truncated answer is resolver_failure") {
  for (auto mode : {dns::testing::server_script::reply::server_failure,
                    dns::testing::server_script::reply::truncated}) {
    lab t;
    t.script.hosts[0] = {"web.test", addr(3), 300};
    t.script.mode = mode;
    const auto c = t.connect("web.test");
    CHECK(c.status == dns::connect_status::resolver_failure);
    CHECK_EQ(c.attempts, 0u);
  }
}

TEST_CASE("dns connect: a resolver with no server is resolver_failure") {
  lab t;
  t.resolver.set_servers({});
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::resolver_failure);
  CHECK_EQ(t.script.queries, 0u);
}

TEST_CASE("dns connect: a lookup that finds no buffer is no_resources, not a failure of the "
          "servers") {
  lab t;
  std::array<lease, 8> taken;
  for (lease& each : taken)
    each = t.resolver_pool.try_acquire();
  CHECK(t.connect("web.test").status == dns::connect_status::no_resources);
  CHECK_EQ(t.script.queries, 0u);
}

TEST_CASE("dns connect: a resolver that refuses .local is local_name") {
  struct refusing_resolver {
    task<dns::result> resolve(const char*, std::uint16_t type, io::cancel_token) {
      dns::result refused;
      refused.code = dns::status::local_name;
      refused.type = type;
      co_return refused;
    }
  };
  lab t;
  refusing_resolver refusing;
  dns::connector connector(refusing, t.streams, t.sim.ex);
  std::optional<dns::connect_status> ended;
  REQUIRE(t.sim.run(status_of(connector, "grinder.local", &ended), seconds(1)));
  CHECK(ended == dns::connect_status::local_name);
}

// A resolver that takes a lookup's context too: it records the context of each lookup asked
// (-1 for one asked without), and has no address for any name.
struct context_resolver {
  std::vector<int> contexts;
  task<dns::result> resolve(const char*, std::uint16_t type, io::cancel_token) {
    contexts.push_back(-1);
    co_return none(type);
  }
  task<dns::result> resolve(const char*, std::uint16_t type, io::cancel_token, int context) {
    contexts.push_back(context);
    co_return none(type);
  }
  static dns::result none(std::uint16_t type) noexcept {
    dns::result out;
    out.code = dns::status::no_data;
    out.type = type;
    return out;
  }
};
task<void> connect_with(auto& connector, int context, std::optional<dns::connect_status>* out) {
  const auto made = co_await connector.connect("web.test", 80, {}, context);
  *out = made.status;
}

TEST_CASE("dns connect: a context given to the connect goes to its lookup; none, and the "
          "resolver is asked without one") {
  lab t;
  context_resolver resolver;
  dns::connector connector(resolver, t.streams, t.sim.ex);
  std::optional<dns::connect_status> ended;
  REQUIRE(t.sim.run(connect_with(connector, 7, &ended), seconds(1)));
  CHECK(ended == dns::connect_status::name_not_found);
  REQUIRE(t.sim.run(status_of(connector, "web.test", &ended), seconds(1)));
  CHECK(resolver.contexts == (std::vector<int>{7, -1}));
}

TEST_CASE("dns connect: an address that refuses is connect_failed") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(4), 300};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connect_failed);
  CHECK(!c.stream.has_value());
  CHECK_EQ(c.attempts, 1u);
  CHECK_EQ(t.connector.stats().attempt_failures, 1u);
  CHECK_EQ(t.connector.stats().attempt_timeouts, 0u);
}

TEST_CASE("dns connect: the addresses are tried in turn: a refusal, then the one that listens") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(4), 300};
  t.script.hosts[1] = {"web.test", addr(3), 300};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv4_endpoint{addr(3), 80});
  CHECK_EQ(c.attempts, 2u);
}

TEST_CASE("dns testing server: a served rotating name moves one entry per answer") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(4), 0}; // refuses; TTL 0: asked again each time
  t.script.hosts[1] = {"web.test", addr(3), 0}; // listens
  t.script.answer_max = 1;
  t.script.rotate = true;
  CHECK(t.connect("web.test").status == dns::connect_status::connect_failed);
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv4_endpoint{addr(3), 80});
  CHECK_EQ(t.script.turn, 2u);
}

TEST_CASE("dns connect: an address that never answers is given up at the attempt's bound and "
          "the next is tried") {
  lab t;
  t.script.hosts[0] = {"web.test", io::ipv4_address::from_octets(10, 0, 0, 9), 300};
  t.script.hosts[1] = {"web.test", addr(3), 300};
  const instant start = t.sim.ex.now();
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK_EQ(c.attempts, 2u);
  CHECK_EQ(t.connector.stats().attempt_failures, 1u);
  const duration took = t.sim.ex.now() - start;
  CHECK(took <= dns::connect_config{}.attempt_timeout + seconds(1));
}

TEST_CASE("dns connect: a bound that is not positive tries no address") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  dns::connector<resolver_type, net::legacy::tcp_stream_source, exec::executor> zero(
      t.resolver, t.streams, t.sim.ex, dns::connect_config{.attempt_timeout = {}});
  connection_type c;
  struct run {
    static task<void> go(decltype(zero)& z, connection_type* out) {
      *out = co_await z.connect("web.test", 80, {});
    }
  };
  REQUIRE(t.sim.run(run::go(zero, &c), seconds(60)));
  CHECK(c.status == dns::connect_status::connect_failed);
  CHECK_EQ(c.attempts, 0u);
}

namespace {
// Stops `src` `after` from now.
task<void> stop_after(exec::executor& ex, io::cancel_source& src, duration after) {
  (void)co_await ex.sleep_for(after);
  src.request_cancel();
}
} // namespace

TEST_CASE("dns connect: a stop while an address is tried is canceled, the rest not tried") {
  lab t;
  t.script.hosts[0] = {"web.test", io::ipv4_address::from_octets(10, 0, 0, 9), 300};
  t.script.hosts[1] = {"web.test", addr(3), 300};
  io::cancel_source caller;
  t.sim.ex.spawn(stop_after(t.sim.ex, caller, seconds(1)));
  const auto c = t.connect("web.test", caller.token());
  CHECK(c.status == dns::connect_status::canceled);
  CHECK_EQ(c.attempts, 1u);
  CHECK_EQ(t.connector.stats().attempt_timeouts, 0u);
}

TEST_CASE("dns connect: a stop while the name is resolved is canceled") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  t.script.mode = dns::testing::server_script::reply::silent;
  io::cancel_source caller;
  t.sim.ex.spawn(stop_after(t.sim.ex, caller, milliseconds(500)));
  const instant start = t.sim.ex.now();
  const auto c = t.connect("web.test", caller.token());
  CHECK(c.status == dns::connect_status::canceled);
  CHECK(t.sim.ex.now() - start < seconds(1));
}

namespace {
// The last octets of the A records of the scripted server's answer to `asked`.
std::string answered(const dns::testing::server_script& sc, const char* asked) {
  dns::reader::question q;
  REQUIRE(q.qname.assign(asked));
  q.type = dns::type_a;
  q.qclass = dns::class_in;
  std::byte out[512];
  const std::size_t n = dns::testing::build_reply(sc, 7, q, out);
  REQUIRE(n != 0);
  dns::reader r(std::span<const std::byte>(out, n));
  const auto h = r.read_header();
  REQUIRE(h.has_value());
  dns::reader::question back;
  REQUIRE(r.read_question(back));
  std::string got;
  for (unsigned i = 0; i < h->ancount; ++i) {
    dns::reader::record rec;
    REQUIRE(r.read_record(rec));
    got += std::to_string(static_cast<unsigned>(rec.rdata[3])) + " ";
  }
  return got;
}
} // namespace

TEST_CASE("dns testing server: a rotating pool answers at most answer_max records, each answer "
          "one entry later") {
  dns::testing::server_script sc;
  for (std::uint8_t i = 0; i < 6; ++i)
    sc.hosts[i] = {"pool.test", addr(static_cast<std::uint8_t>(10 + i)), 60};
  sc.hosts[6] = {"other.test", addr(99), 60};
  CHECK_EQ(answered(sc, "pool.test"), "10 11 12 13 14 15 ");
  sc.answer_max = 4;
  CHECK_EQ(answered(sc, "pool.test"), "10 11 12 13 ");
  sc.rotate = true;
  sc.turn = 1;
  CHECK_EQ(answered(sc, "pool.test"), "11 12 13 14 ");
  sc.turn = 4;
  CHECK_EQ(answered(sc, "pool.test"), "14 15 10 11 ");
  sc.turn = 6; // a full turn: from the first again
  CHECK_EQ(answered(sc, "pool.test"), "10 11 12 13 ");
  CHECK_EQ(answered(sc, "other.test"), "99 ");
}
