// dns::connector over dual-stack streams on a simulated segment of IPv6 hosts: AAAA then A
// asked of the scripted server (an IPv4 one, at its mapped address), the addresses tried
// with the families interleaved from IPv6's first, an IPv4 address reached mapped, and how
// a connect with no address ends; then the RFC 8305 race on the simulated clock, with a
// scripted resolver whose answers come at set times and streams that drop, slow or refuse
// an attempt: when each attempt starts, which wins, and that every loser is closed.
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>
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

using resolver_type = dns::resolver<net::legacy::udp6_socket_source, exec::executor, 4>;
using connector_type =
    dns::connector<resolver_type, net::legacy::tcp6_stream_source, exec::executor>;
using connection_type = dns::connection<connector_type::stream_type, io::ipv6_endpoint>;

// Host 1 serves DNS over IPv4, host 2 asks, host 3 listens on port 80 in both families
// (one dual-stack listener), host 4 has nothing on it. Each host's link-local address is
// its IPv6 one (one interface: no zone).
struct lab {
  lab() {
    for (std::uint8_t i = 1; i <= 4; ++i)
      sim.add_host(i);
    VTR_ASSERT(sim.run_until(
        [&] {
          for (auto& h : sim.hosts)
            if (h->net.ipv6_link_local().is_any())
              return false;
          return true;
        },
        seconds(10)));
    dns_socket.emplace(sim.hosts[0]->net.udp_bind(dns::server_port));
    sim.ex.spawn(dns::testing::serve(*dns_socket, dns_pool, script, stop.token()));
    listener = sim.hosts[2]->net.tcp6_listen(80);
    sockets = net::legacy::udp6_socket_source(net::udp6_socket_source{&sim.hosts[1]->net});
    streams = net::legacy::tcp6_stream_source(net::tcp6_stream_source{&sim.hosts[1]->net});
    const io::ipv6_endpoint server{io::ipv6_address::mapped(addr(1)), dns::server_port};
    resolver.set_servers(std::span(&server, 1));
  }
  ~lab() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  io::ipv6_address six(std::size_t host) { return sim.hosts[host - 1]->net.ipv6_link_local(); }
  connection_type connect(const char* host, io::cancel_token token = {}) {
    connection_type out;
    REQUIRE(sim.run(run_connect(*this, host, token, &out), seconds(120)));
    return out;
  }
  static task<void> run_connect(lab& self, const char* host, io::cancel_token token,
                                connection_type* out) {
    *out = co_await self.connector.connect(host, 80, token);
  }

  net::testing::basic_sim_network<net::testing::with_ipv6> sim;
  fixed_buffer_pool<2048, 4> dns_pool;
  fixed_buffer_pool<2048, 8> resolver_pool;
  std::optional<net::udp_socket> dns_socket;
  dns::testing::server_script script;
  net::tcp6_listener listener;
  net::legacy::udp6_socket_source sockets{net::udp6_socket_source{nullptr}};
  net::legacy::tcp6_stream_source streams;
  io::cancel_source stop;
  resolver_type resolver{sockets, sim.ex, resolver_pool, dns::config{.seed = random::key{7, 7}}};
  connector_type connector{resolver, streams, sim.ex};
};

} // namespace

TEST_CASE("dns connect dual: a name with AAAA and A records is connected to over IPv6, both "
          "asked, AAAA first") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300, t.six(3)};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.stream.has_value());
  CHECK(c.peer == io::ipv6_endpoint{t.six(3), 80});
  CHECK_EQ(c.attempts, 1u);
  CHECK_EQ(t.script.queries, 2u);
  CHECK_EQ(t.resolver.stats().queries, 2u);
}

namespace {
// A resolver that takes a lookup's context too: it records each lookup's type and context
// (-1 for one asked without), and has no address for any name.
struct context_resolver {
  std::vector<std::pair<std::uint16_t, int>> asked;
  task<dns::result> resolve(const char*, std::uint16_t type, io::cancel_token) {
    asked.emplace_back(type, -1);
    co_return none(type);
  }
  task<dns::result> resolve(const char*, std::uint16_t type, io::cancel_token, int context) {
    asked.emplace_back(type, context);
    co_return none(type);
  }
  static dns::result none(std::uint16_t type) noexcept {
    dns::result out;
    out.code = dns::status::no_data;
    out.type = type;
    return out;
  }
};
template <class... Context>
task<void> connect_with(auto& connector, std::optional<dns::connect_status>* out,
                        Context... context) {
  const auto made = co_await connector.connect("web.test", 80, {}, context...);
  *out = made.status;
}
} // namespace

TEST_CASE("dns connect dual: a context given to the connect goes to both its lookups; none, "
          "and the resolver is asked without one") {
  lab t;
  context_resolver resolver;
  dns::connector connector(resolver, t.streams, t.sim.ex, dns::connect_config{},
                           dns::happy_eyeballs_config{});
  std::optional<dns::connect_status> ended;
  REQUIRE(t.sim.run(connect_with(connector, &ended, 7), seconds(5)));
  CHECK(ended == dns::connect_status::name_not_found);
  REQUIRE(t.sim.run(connect_with(connector, &ended), seconds(5)));
  using asked = std::pair<std::uint16_t, int>;
  CHECK(resolver.asked ==
        (std::vector<asked>{
            {dns::type_aaaa, 7}, {dns::type_a, 7}, {dns::type_aaaa, -1}, {dns::type_a, -1}}));
}

TEST_CASE("dns connect dual: a name with A records alone is connected to at the mapped "
          "address") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{io::ipv6_address::mapped(addr(3)), 80});
  CHECK_EQ(c.attempts, 1u);
  CHECK_EQ(t.script.queries, 2u);
}

TEST_CASE("dns connect dual: a name with AAAA records alone is connected to over IPv6") {
  lab t;
  t.script.hosts[0] = {"web.test", {}, 300, t.six(3)};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{t.six(3), 80});
}

TEST_CASE("dns connect dual: an address of either family as the host is connected to without a "
          "query") {
  lab t;
  const auto four = t.connect("10.0.0.3");
  CHECK(four.status == dns::connect_status::connected);
  CHECK(four.peer == io::ipv6_endpoint{io::ipv6_address::mapped(addr(3)), 80});
  char text[64] = {};
  io::format(t.six(3), text);
  const auto six = t.connect(text);
  CHECK(six.status == dns::connect_status::connected);
  CHECK(six.peer == io::ipv6_endpoint{t.six(3), 80});
  CHECK_EQ(t.script.queries, 0u);
}

TEST_CASE("dns connect dual: an IPv6 address that refuses falls back to the IPv4 one") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300, t.six(4)};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{io::ipv6_address::mapped(addr(3)), 80});
  CHECK_EQ(c.attempts, 2u);
  CHECK_EQ(t.connector.stats().attempt_failures, 1u);
}

TEST_CASE("dns connect dual: the families are interleaved, IPv6 first: AAAA, A, AAAA") {
  lab t;
  t.script.hosts[0] = {"web.test", {}, 300, t.six(4)}; // refuses
  t.script.hosts[1] = {"web.test", {}, 300, t.six(3)}; // listens
  t.script.hosts[2] = {"web.test", addr(4), 300};      // refuses
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{t.six(3), 80});
  CHECK_EQ(c.attempts, 3u);
}

TEST_CASE("dns connect dual: every address refusing is connect_failed after each was tried") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(4), 300, t.six(4)};
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::connect_failed);
  CHECK(!c.stream.has_value());
  CHECK_EQ(c.attempts, 2u);
}

TEST_CASE("dns connect dual: a name the server does not know is name_not_found at the first "
          "NXDOMAIN") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  const auto c = t.connect("nowhere.test");
  CHECK(c.status == dns::connect_status::name_not_found);
  CHECK_EQ(c.attempts, 0u);
  CHECK_EQ(t.script.queries, 2u); // both asked at once (RFC 8305 3)
  CHECK_EQ(t.connector.stats().lookup_failures, 1u);
}

TEST_CASE("dns connect dual: a host name that is not valid is name_not_found without a query") {
  lab t;
  const auto c = t.connect("bad..name");
  CHECK(c.status == dns::connect_status::name_not_found);
  CHECK_EQ(t.script.queries, 0u);
  CHECK_EQ(t.connector.stats().lookups, 1u);
}

TEST_CASE("dns connect dual: a server that never answers is resolver_timeout after both "
          "lookups") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  t.script.mode = dns::testing::server_script::reply::silent;
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::resolver_timeout);
  CHECK_EQ(t.script.queries, 6u); // three rounds of one server, for AAAA and then for A
}

TEST_CASE("dns connect dual: SERVFAIL for both lookups is resolver_failure, nothing tried") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  t.script.mode = dns::testing::server_script::reply::server_failure;
  const auto c = t.connect("web.test");
  CHECK(c.status == dns::connect_status::resolver_failure);
  CHECK_EQ(c.attempts, 0u);
}

namespace {
// Stops `src` `after` from now.
task<void> stop_after(exec::executor& ex, io::cancel_source& src, duration after) {
  (void)co_await ex.sleep_for(after);
  src.request_cancel();
}
} // namespace

TEST_CASE("dns connect dual: a stop during the lookups is canceled at once") {
  lab t;
  t.script.hosts[0] = {"web.test", addr(3), 300};
  t.script.mode = dns::testing::server_script::reply::silent;
  io::cancel_source caller;
  t.sim.ex.spawn(stop_after(t.sim.ex, caller, milliseconds(500)));
  const instant start = t.sim.ex.now();
  const auto c = t.connect("web.test", caller.token());
  CHECK(c.status == dns::connect_status::canceled);
  CHECK_EQ(t.script.queries, 2u);
  CHECK(t.sim.ex.now() - start < milliseconds(510));
}

// --- the race (RFC 8305), over lookups and connections whose timing the test sets ----------

namespace {

// Longer than any case runs: a wait that only its cancel ends.
constexpr duration forever = seconds(3600);

// A resolver whose AAAA and A answers come after set delays: what it was asked, when, and
// which lookups were canceled.
struct timed_resolver {
  struct reply {
    dns::result answer{};
    duration after{};
    bool never = false; // no answer: the lookup waits for its cancel
  };
  explicit timed_resolver(exec::executor& executor) noexcept : ex(&executor) {}

  task<dns::result> resolve(const char* /*host*/, std::uint16_t type, io::cancel_token stop) {
    const std::size_t index = asks++;
    asked_type[index] = type;
    asked_at[index] = ex->now();
    const reply& r = type == dns::type_aaaa ? aaaa : a_reply;
    const auto slept = co_await ex->sleep_until(ex->now() + (r.never ? forever : r.after), stop);
    if (!slept) {
      ++canceled;
      dns::result none;
      none.code = dns::status::canceled;
      co_return none;
    }
    co_return r.answer;
  }

  exec::executor* ex;
  reply aaaa, a_reply; // the AAAA and A answers
  std::size_t asks = 0, canceled = 0;
  std::array<std::uint16_t, 2> asked_type{};
  std::array<instant, 2> asked_at{};
};

dns::result answer_of(io::ipv6_address address) {
  dns::result r;
  r.code = dns::status::ok;
  r.count = 1;
  for (std::size_t i = 0; i < 16; ++i)
    r.addresses[0][i] = static_cast<std::byte>(address.bytes[i]);
  return r;
}
dns::result answer_of(io::ipv4_address address) {
  dns::result r;
  r.code = dns::status::ok;
  r.count = 1;
  for (int i = 0; i < 4; ++i)
    r.addresses[0][i] = static_cast<std::byte>(address.octet(i));
  return r;
}

// What racing_streams throws for its `throws` address.
struct source_failure {};

// The simulated network's dual-stack connections, with an address whose SYNs are dropped
// (its attempt waits for its cancel), one whose connection completes late (a loser that
// connected) and one whose connect throws 5 ms on: when each attempt started, how many
// ended or were canceled, and how many of the streams it gave were closed.
struct racing_streams {
  using inner_type = net::legacy::tcp6_stream_source;
  using endpoint_type = io::ipv6_endpoint;
  // The inner stream, whose close() is counted.
  struct stream_type {
    inner_type::stream_type inner;
    racing_streams* owner;
    auto read(vtr::lease buffer, io::cancel_token t) { return inner.read(std::move(buffer), t); }
    auto write(vtr::lease buffer, io::cancel_token t) { return inner.write(std::move(buffer), t); }
    auto write(vtr::lease buffer, io::cancel_token t, io::write_option o) {
      return inner.write(std::move(buffer), t, o);
    }
    decltype(auto) shutdown_write() { return inner.shutdown_write(); }
    void close() {
      ++owner->closes;
      inner.close();
    }
  };
  racing_streams(inner_type& inner_source, exec::executor& executor) noexcept
      : inner(&inner_source), ex(&executor) {}

  task<io::result<stream_type>> connect(endpoint_type to, io::cancel_token stop) {
    const std::size_t index = started++;
    started_to[index] = to;
    started_at[index] = ex->now();
    if (to.address() == throws) {
      (void)co_await ex->sleep_for(milliseconds(5));
      ++ended;
      throw source_failure{};
    }
    if (to.address() == hole) {
      (void)co_await ex->sleep_until(ex->now() + forever, stop);
      ++canceled;
      ++ended;
      co_return std::unexpected(io::error::canceled);
    }
    auto made = co_await inner->connect(to, stop);
    if (made && to.address() == slow)
      (void)co_await ex->sleep_for(slow_by); // the completion comes late, whatever the cancel
    ++ended;
    if (!made)
      co_return std::unexpected(made.error());
    co_return stream_type{std::move(*made), this};
  }

  inner_type* inner;
  exec::executor* ex;
  io::ipv6_address hole{}, slow{}, throws{};
  duration slow_by{};
  std::size_t started = 0, ended = 0, canceled = 0, closes = 0;
  std::array<io::ipv6_endpoint, 8> started_to{};
  std::array<instant, 8> started_at{};
};

using race_connector =
    dns::connector<timed_resolver, racing_streams, exec::executor, vtr::testing::counting_frames>;
using race_connection = dns::connection<racing_streams::stream_type, io::ipv6_endpoint>;

// The lab's hosts with the timed resolver and the racing streams.
struct race_lab : lab {
  race_connection race(io::cancel_token token = {}) {
    race_connection out;
    start = sim.ex.now();
    REQUIRE(sim.run(run_race(*this, token, &out), seconds(120)));
    took = sim.ex.now() - start;
    return out;
  }
  static task<void> run_race(race_lab& self, io::cancel_token token, race_connection* out) {
    *out = co_await self.racer.connect("web.test", 80, token);
  }
  static task<void> run_with(race_connector& with, race_connection* out) {
    *out = co_await with.connect("web.test", 80, {});
  }
  static task<void> run_catching(race_lab& self, bool* threw) {
    try {
      (void)co_await self.racer.connect("web.test", 80, {});
    } catch (const source_failure&) {
      *threw = true;
    }
  }
  static task<void> run_refused(race_lab& self, bool* threw) {
    try {
      (void)co_await self.racer.connect("web.test", 80, {});
    } catch (const vtr::out_of_space& e) {
      *threw = e.is(vtr::errc::no_space);
    }
  }
  duration since_start(std::size_t attempt) const { return racing.started_at[attempt] - start; }

  timed_resolver lookups{sim.ex};
  racing_streams racing{streams, sim.ex};
  vtr::testing::counting_frames frames;
  race_connector racer{lookups, racing, sim.ex, {}, {}, frames};
  instant start{};
  duration took{};
};

} // namespace

TEST_CASE("dns connect dual: both lookups are asked before either answers, AAAA first "
          "(RFC 8305 3)") {
  race_lab t;
  t.lookups.aaaa = {answer_of(t.six(3)), milliseconds(30)};
  t.lookups.a_reply = {answer_of(addr(3)), milliseconds(10)};
  const auto c = t.race();
  REQUIRE(t.lookups.asks == 2u);
  CHECK(t.lookups.asked_type[0] == dns::type_aaaa);
  CHECK(t.lookups.asked_type[1] == dns::type_a);
  CHECK(t.lookups.asked_at[1] == t.start); // before the first answer, 10 ms on
  CHECK(c.status == dns::connect_status::connected);
}

TEST_CASE("dns connect dual: an A answer, then AAAA within the Resolution Delay: IPv6 is "
          "tried first") {
  race_lab t;
  t.lookups.aaaa = {answer_of(t.six(3)), milliseconds(40)};
  t.lookups.a_reply = {answer_of(addr(3)), milliseconds(10)};
  const auto c = t.race();
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{t.six(3), 80});
  CHECK_EQ(c.attempts, 1u);
  CHECK(t.since_start(0) == milliseconds(40)); // as AAAA answered, not at the delay's end
}

TEST_CASE("dns connect dual: an A answer, and AAAA after the Resolution Delay: IPv4 is tried "
          "50 ms after A, and the AAAA lookup canceled once connected") {
  race_lab t;
  t.lookups.aaaa = {answer_of(t.six(3)), milliseconds(500)};
  t.lookups.a_reply = {answer_of(addr(3)), milliseconds(10)};
  const auto c = t.race();
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{io::ipv6_address::mapped(addr(3)), 80});
  CHECK_EQ(c.attempts, 1u);
  CHECK(t.since_start(0) == milliseconds(60));
  CHECK_EQ(t.lookups.canceled, 1u);
  CHECK(t.took < milliseconds(100));
}

TEST_CASE("dns connect dual: an IPv6 address that drops SYNs: IPv4 is connected 250 ms on, "
          "not after the attempt's 5 s, and the IPv6 attempt canceled") {
  race_lab t;
  t.racing.hole = t.six(4);
  t.lookups.aaaa = {answer_of(t.six(4)), milliseconds(1)};
  t.lookups.a_reply = {answer_of(addr(3)), milliseconds(1)};
  const auto c = t.race();
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{io::ipv6_address::mapped(addr(3)), 80});
  CHECK_EQ(c.attempts, 2u);
  CHECK(t.since_start(1) - t.since_start(0) == milliseconds(250));
  CHECK(t.took < milliseconds(300));
  CHECK_EQ(t.racing.canceled, 1u);
  CHECK_EQ(t.racing.ended, 2u); // reclaimed before the connect returned
  CHECK_EQ(t.racer.stats().attempt_failures, 0u);
}

TEST_CASE("dns connect dual: the Connection Attempt Delay is the configured one") {
  race_lab t;
  race_connector slower{t.lookups, t.racing, t.sim.ex, {}, {.attempt_delay = milliseconds(700)},
                        t.frames};
  t.racing.hole = t.six(4);
  t.lookups.aaaa = {answer_of(t.six(4)), milliseconds(1)};
  t.lookups.a_reply = {answer_of(addr(3)), milliseconds(1)};
  race_connection c;
  REQUIRE(t.sim.run(race_lab::run_with(slower, &c), seconds(120)));
  CHECK(c.status == dns::connect_status::connected);
  CHECK(t.since_start(1) - t.since_start(0) == milliseconds(700));
}

TEST_CASE("dns connect dual: a loser that connected after the win is closed") {
  race_lab t;
  t.racing.slow = t.six(3);
  t.racing.slow_by = milliseconds(400);
  t.lookups.aaaa = {answer_of(t.six(3)), milliseconds(1)};
  t.lookups.a_reply = {answer_of(addr(3)), milliseconds(1)};
  const auto c = t.race();
  CHECK(c.status == dns::connect_status::connected);
  CHECK(c.peer == io::ipv6_endpoint{io::ipv6_address::mapped(addr(3)), 80});
  CHECK_EQ(t.racing.closes, 1u); // the IPv6 one; the winner is open
  CHECK_EQ(t.racing.ended, 2u);
  CHECK(t.took >= milliseconds(400)); // the connect waited for the loser's end
}

TEST_CASE("dns connect dual: every address refusing: each tried, the next 10 ms after a "
          "refusal, then connect_failed") {
  race_lab t;
  t.lookups.aaaa = {answer_of(t.six(4)), milliseconds(1)};
  t.lookups.a_reply = {answer_of(addr(4)), milliseconds(1)};
  const auto c = t.race();
  CHECK(c.status == dns::connect_status::connect_failed);
  CHECK(!c.stream.has_value());
  CHECK_EQ(c.attempts, 2u);
  CHECK(t.since_start(1) - t.since_start(0) == milliseconds(10));
  CHECK_EQ(t.racer.stats().attempt_failures, 2u);
}

TEST_CASE("dns connect dual: a stop mid-race cancels each attempt and the lookup still asked, "
          "and returns once they ended") {
  race_lab t;
  t.racing.hole = t.six(4);
  dns::result three = answer_of(t.six(4));
  three.addresses[1] = three.addresses[0];
  three.addresses[2] = three.addresses[0];
  three.count = 3; // three addresses that drop SYNs
  t.lookups.aaaa = {three, milliseconds(1)};
  t.lookups.a_reply.never = true;
  io::cancel_source caller;
  t.sim.ex.spawn(stop_after(t.sim.ex, caller, milliseconds(400)));
  const auto c = t.race(caller.token());
  CHECK(c.status == dns::connect_status::canceled);
  CHECK_EQ(c.attempts, 2u); // none started after the stop
  CHECK_EQ(t.racing.canceled, 2u);
  CHECK_EQ(t.lookups.canceled, 1u);
  CHECK_EQ(t.racer.stats().attempt_timeouts, 0u);
  CHECK(t.took < milliseconds(410));
}

TEST_CASE("dns connect dual: a refused frame, whichever it is, throws out_of_space once the "
          "children already started have ended") {
  // The connect's own frame (unless its caller's holds it) and two lookups, then attempts.
  constexpr std::size_t before_attempts = vtr::testing::elides_awaited_frames ? 2 : 3;
  std::size_t nth = 0;
  for (bool refused = true; refused; ++nth) {
    REQUIRE(nth < 20);
    race_lab t;
    t.racing.hole = t.six(4); // the first attempt is still under way when the second starts
    t.lookups.aaaa = {answer_of(t.six(4)), milliseconds(1)};
    t.lookups.a_reply = {answer_of(addr(3)), milliseconds(1)};
    t.frames.refuse_after = nth;
    t.frames.refusals = 1;
    bool threw = false;
    REQUIRE(t.sim.run(race_lab::run_refused(t, &threw), seconds(120)));
    refused = t.frames.refused != 0;
    CHECK_EQ(threw, refused);
    CHECK_EQ(t.frames.in_use(), 0u);
    CHECK_EQ(t.racing.ended, t.racing.started);
    // Nothing more is tried after the refusal.
    CHECK_EQ(t.racing.started, nth > before_attempts ? nth - before_attempts : 0u);
  }
  CHECK_EQ(nth, before_attempts + 2 + 1); // two attempts, and the round with none refused
}

TEST_CASE("dns connect dual: local_name is said unless the other lookup failed for a reason of its "
          "own") {
  const auto ends = [](dns::status six, dns::status four) {
    race_lab t;
    t.lookups.aaaa.answer.code = six;
    t.lookups.a_reply.answer.code = four;
    return t.race().status;
  };
  using enum dns::status;
  CHECK(ends(local_name, local_name) == dns::connect_status::local_name);
  CHECK(ends(local_name, no_data) == dns::connect_status::local_name);
  CHECK(ends(no_data, local_name) == dns::connect_status::local_name);
  CHECK(ends(local_name, server_failure) == dns::connect_status::resolver_failure);
}

TEST_CASE("dns connect dual: a Connection Attempt Delay out of range tries no address") {
  race_lab t;
  race_connector refused{t.lookups, t.racing, t.sim.ex, {}, {.attempt_delay = milliseconds(50)},
                         t.frames};
  t.lookups.aaaa = {answer_of(t.six(3)), milliseconds(1)};
  t.lookups.a_reply = {answer_of(addr(3)), milliseconds(1)};
  race_connection c;
  REQUIRE(t.sim.run(race_lab::run_with(refused, &c), seconds(120)));
  CHECK(c.status == dns::connect_status::connect_failed);
  CHECK_EQ(c.attempts, 0u);
  CHECK_EQ(t.racing.started, 0u);
}

TEST_CASE("dns connect dual: an attempt past its bound is a timeout, and the next starts then, "
          "before the Connection Attempt Delay") {
  race_lab t;
  race_connector bounded{t.lookups, t.racing,
                         t.sim.ex,  dns::connect_config{.attempt_timeout = milliseconds(100)},
                         {},        t.frames};
  t.racing.hole = t.six(4);
  t.lookups.aaaa = {answer_of(t.six(4)), milliseconds(1)};
  t.lookups.a_reply = {answer_of(addr(3)), milliseconds(1)};
  race_connection c;
  REQUIRE(t.sim.run(race_lab::run_with(bounded, &c), seconds(120)));
  CHECK(c.status == dns::connect_status::connected);
  CHECK(t.racing.started_at[1] - t.racing.started_at[0] == milliseconds(100));
  CHECK_EQ(bounded.stats().attempt_timeouts, 1u);
  CHECK_EQ(bounded.stats().attempt_failures, 1u);
}

TEST_CASE("dns connect dual: an attempt that throws ends the race; the exception reaches the "
          "caller once the others ended") {
  race_lab t;
  t.racing.throws = t.six(3);
  t.lookups.aaaa = {answer_of(t.six(3)), milliseconds(1)};
  t.lookups.a_reply.never = true;
  bool threw = false;
  t.start = t.sim.ex.now();
  REQUIRE(t.sim.run(race_lab::run_catching(t, &threw), seconds(120)));
  CHECK(threw);
  CHECK_EQ(t.racing.started, 1u);
  CHECK_EQ(t.lookups.canceled, 1u); // A's lookup canceled and ended first
  CHECK(t.sim.ex.now() - t.start < milliseconds(250));
}

TEST_CASE("dns connect dual: the race's frames come from the connector's Frames, each freed") {
  race_lab t;
  t.racing.hole = t.six(4);
  t.lookups.aaaa = {answer_of(t.six(4)), milliseconds(1)};
  t.lookups.a_reply = {answer_of(addr(3)), milliseconds(1)};
  const auto c = t.race();
  CHECK(c.status == dns::connect_status::connected);
  // Two lookups and two attempts, and the connect's own unless awaited into its caller's.
  const std::size_t expected = vtr::testing::elides_awaited_frames ? 4u : 5u;
  CHECK_EQ(t.frames.allocations, expected);
  CHECK_EQ(t.frames.frees, expected);
}
