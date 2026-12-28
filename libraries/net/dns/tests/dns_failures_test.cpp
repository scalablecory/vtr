// A lookup that failed is remembered (RFC 9520 3.2, decision 0236): how long, what ends it, what
// is no failure, and what a stranger's names can push out. Then how often a server is asked
// (3.1). On the native stack over a simulated segment.
#include <array>
#include <optional>
#include <string>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/net/testing/stop_sweep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::testing::server_script;
using net::testing::addr;
using reply = server_script::reply;

namespace {

using sockets = net::legacy::udp_socket_source;
template <std::size_t Slots>
using slotted = dns::resolver<sockets, exec::executor, Slots>;

// Host 1 asks hosts 2 and 3, who know www.test and mail.test.
struct failing_lab {
  explicit failing_lab(reply mode = reply::server_failure, bool configured = true)
      : client(sim.add_host(1, configured).net) {
    for (std::size_t i = 0; i < 2; ++i) {
      net::stack& host = sim.add_host(static_cast<std::uint8_t>(i + 2)).net;
      scripts[i].hosts[0] = {"www.test", addr(80), 300};
      scripts[i].hosts[1] = {"mail.test", addr(25), 300};
      sim.ex.spawn(serve(host, scripts[i], stop.token()));
    }
    set_mode(mode);
  }
  ~failing_lab() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  static task<void> serve(net::stack& host, server_script& script, io::cancel_token stop) {
    fixed_buffer_pool<2048, 4> buffers;
    auto socket = host.udp_bind(dns::server_port);
    co_await dns::testing::serve(socket, buffers, script, stop);
  }
  void set_mode(reply mode) { scripts[0].mode = scripts[1].mode = mode; }
  void use_servers(auto& asked) const { asked.set_servers(servers); }

  static task<void> look(auto& asked, const char* host, std::uint16_t type, io::cancel_token stop,
                         std::optional<dns::result>* out) {
    *out = co_await asked.resolve(host, type, stop);
  }
  dns::result resolve(auto& asked, const char* host = "www.test", std::uint16_t type = dns::type_a,
                      io::cancel_token canceled = {}) {
    std::optional<dns::result> out;
    VTR_ASSERT(sim.run(look(asked, host, type, canceled, &out), seconds(120)));
    return *out;
  }
  void wait(duration span) { net::testing::detail::run_for(sim, span); }
  // Milliseconds from now until the failure ends.
  std::int64_t held(const dns::result& failed) {
    return (failed.expires - sim.ex.now()).ns / 1'000'000;
  }

  net::testing::sim_network sim;
  net::stack& client;
  std::array<server_script, 2> scripts{};
  std::array<io::ipv4_endpoint, 2> servers{{{addr(2), 0}, {addr(3), 0}}};
  io::cancel_source stop;
  fixed_buffer_pool<2048, 8> pool;
  sockets source{net::udp_socket_source{&client}};
  dns::config cfg{.seed = random::key{7, 7}, .timeout = milliseconds(100)};
};

} // namespace

TEST_CASE("dns failures: a failed lookup is remembered for a second, given again as what it was "
          "and with no server asked, and then the servers are asked") {
  for (const reply mode : {reply::server_failure, reply::silent}) {
    failing_lab t(mode);
    dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
    t.use_servers(asked);
    const auto code = mode == reply::silent ? dns::status::timed_out : dns::status::server_failure;
    const auto first = t.resolve(asked);
    CHECK(first.code == code);
    CHECK(!first.from_cache);
    CHECK_EQ(t.held(first), 1000);
    const unsigned queries = t.scripts[0].queries;
    t.wait(milliseconds(999));
    const auto again = t.resolve(asked);
    CHECK(again.code == code);
    CHECK(again.from_cache);
    CHECK(again.expires == first.expires);
    CHECK_EQ(t.scripts[0].queries, queries);
    CHECK_EQ(asked.stats().failure_hits, 1u);
    CHECK_EQ(asked.stats().negative_hits, 0u);
    t.wait(milliseconds(1));
    CHECK(!t.resolve(asked).from_cache);
    CHECK_EQ(t.scripts[0].queries, 2 * queries);
  }
}

TEST_CASE("dns failures: while a lookup goes on failing it is remembered twice as long each time, "
          "up to max_failure_ttl") {
  failing_lab t;
  dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
  t.use_servers(asked);
  std::string held;
  for (int i = 0; i < 8; ++i) {
    const auto failed = t.resolve(asked);
    held += std::to_string(t.held(failed) / 1000) + " ";
    t.wait(failed.expires - t.sim.ex.now());
  }
  CHECK_EQ(held, std::string("1 2 4 8 16 30 30 30 "));
}

TEST_CASE("dns failures: a program that asks ten times a second for an hour of failures sends a "
          "server some 370 queries") {
  failing_lab t;
  dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
  t.use_servers(asked);
  for (int i = 0; i < 36'000; ++i) {
    CHECK(t.resolve(asked).code == dns::status::server_failure);
    t.wait(milliseconds(100));
  }
  // Three a lookup: five lookups while the time grows to 30 s, then one in 30 s.
  CHECK(t.scripts[0].queries >= 360);
  CHECK(t.scripts[0].queries <= 375);
}

TEST_CASE("dns failures: an answer ends the memory, one with TTL 0 too: the next failure is held "
          "for a second again") {
  for (const std::uint32_t ttl : {1u, 0u}) {
    failing_lab t;
    dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
    t.use_servers(asked);
    for (int i = 0; i < 3; ++i)
      t.wait(t.resolve(asked).expires - t.sim.ex.now());
    t.set_mode(reply::answer);
    t.scripts[0].hosts[0].ttl = ttl;
    CHECK(t.resolve(asked).code == dns::status::ok);
    t.set_mode(reply::server_failure);
    t.wait(seconds(1));
    CHECK_EQ(t.held(t.resolve(asked)), 1000);
  }
}

TEST_CASE("dns failures: a failure max_failure_ttl after the last one ended begins anew") {
  for (const bool late : {false, true}) {
    failing_lab t;
    dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
    t.use_servers(asked);
    const auto first = t.resolve(asked);
    t.wait(first.expires + seconds(30) - t.sim.ex.now() - milliseconds(late ? 0 : 20));
    CHECK_EQ(t.held(t.resolve(asked)), late ? 1000 : 2000);
  }
}

TEST_CASE("dns failures: flush and set_servers forget a failure, also one of a lookup under way") {
  for (const bool by_flush : {false, true}) {
    failing_lab t;
    dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
    t.use_servers(asked);
    const auto forget = [&] { by_flush ? asked.flush() : t.use_servers(asked); };
    CHECK(t.resolve(asked).code == dns::status::server_failure);
    forget();
    t.set_mode(reply::silent);
    CHECK(!t.resolve(asked).from_cache);
    forget();
    std::optional<dns::result> out; // forgotten while it waits for the last answer
    t.sim.ex.spawn(failing_lab::look(asked, "www.test", dns::type_a, {}, &out));
    t.wait(milliseconds(990));
    CHECK(!out.has_value());
    forget();
    t.wait(milliseconds(20));
    REQUIRE(out.has_value());
    CHECK(out->code == dns::status::timed_out);
    CHECK(out->expires == instant{});
    CHECK(!t.resolve(asked).from_cache);
  }
}

TEST_CASE("dns failures: a lookup of which no query could leave is not remembered, and works once "
          "the host has an address") {
  failing_lab t(reply::answer, false);
  dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
  t.use_servers(asked);
  const auto failed = t.resolve(asked);
  CHECK(failed.code == dns::status::timed_out);
  CHECK(failed.expires == instant{});
  CHECK_EQ(t.scripts[0].queries, 0u);
  t.client.configure({addr(1), 24, {}});
  CHECK(t.resolve(asked).code == dns::status::ok);
}

TEST_CASE("dns failures: a lookup canceled, or without a buffer, is no failure of the servers") {
  failing_lab t(reply::silent);
  dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
  t.use_servers(asked);
  io::cancel_source cancel;
  t.sim.w.at(t.sim.ex.now() + milliseconds(50), [&] { cancel.request_cancel(); });
  CHECK(t.resolve(asked, "www.test", dns::type_a, cancel.token()).code == dns::status::canceled);
  t.set_mode(reply::answer);
  {
    std::array<lease, 8> all;
    for (auto& l : all)
      l = t.pool.try_acquire();
    CHECK(t.resolve(asked).code == dns::status::no_resources);
  }
  CHECK(t.resolve(asked).code == dns::status::ok);
}

TEST_CASE("dns failures: a failure is of a name and a type") {
  failing_lab t;
  dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
  t.use_servers(asked);
  CHECK(t.resolve(asked).code == dns::status::server_failure);
  t.set_mode(reply::answer);
  CHECK(t.resolve(asked, "mail.test").code == dns::status::ok);
  CHECK(t.resolve(asked, "www.test", dns::type_aaaa).code == dns::status::no_data);
  CHECK(t.resolve(asked).from_cache);
}

TEST_CASE("dns failures: two lookups of a name that fail together are one failure") {
  failing_lab t;
  dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
  t.use_servers(asked);
  std::array<std::optional<dns::result>, 2> out;
  for (auto& o : out)
    t.sim.ex.spawn(failing_lab::look(asked, "www.test", dns::type_a, {}, &o));
  t.wait(milliseconds(500));
  REQUIRE((out[0].has_value() && out[1].has_value()));
  CHECK(out[0]->expires == out[1]->expires);
  t.wait(out[0]->expires - t.sim.ex.now());
  CHECK_EQ(t.held(t.resolve(asked)), 2000);
}

TEST_CASE("dns failures: a hundred names that fail push one answer at most out of a full cache") {
  failing_lab t(reply::answer);
  t.cfg.failure_ttl = 30; // longer than the answers', which would go first if it went by time
  slotted<4> asked(t.source, t.sim.ex, t.pool, t.cfg);
  t.use_servers(asked);
  const std::array<const char*, 4> good{"a.test", "b.test", "www.test", "mail.test"};
  t.scripts[0].hosts[2] = {"a.test", addr(70), 300};
  t.scripts[0].hosts[3] = {"b.test", addr(71), 300};
  for (auto& host : t.scripts[0].hosts)
    host.ttl = 20;
  for (const char* host : good)
    CHECK(t.resolve(asked, host).code == dns::status::ok);
  t.set_mode(reply::server_failure);
  for (int i = 0; i < 100; ++i) {
    const std::string bad = "bad" + std::to_string(i) + ".test";
    CHECK(t.resolve(asked, bad.c_str()).code == dns::status::server_failure);
  }
  int kept = 0;
  for (const char* host : good)
    kept += t.resolve(asked, host).code == dns::status::ok ? 1 : 0;
  CHECK_EQ(kept, 3);
}

TEST_CASE("dns failures: a resolver without a cache remembers a failure too, until an answer") {
  failing_lab t;
  slotted<0> asked(t.source, t.sim.ex, t.pool, t.cfg);
  t.use_servers(asked);
  CHECK(!t.resolve(asked).from_cache);
  CHECK(t.resolve(asked).from_cache);
  t.set_mode(reply::answer);
  t.wait(seconds(1));
  CHECK(t.resolve(asked).code == dns::status::ok);
  CHECK(!t.resolve(asked).from_cache);
  t.set_mode(reply::server_failure);
  CHECK_EQ(t.held(t.resolve(asked)), 1000);
}

TEST_CASE("dns failures: a server is asked three times at most for a lookup, one named twice "
          "too (RFC 9520 3.1)") {
  failing_lab t(reply::silent);
  t.cfg.attempts = 3;
  dns::resolver asked(t.source, t.sim.ex, t.pool, t.cfg);
  const std::array<io::ipv4_endpoint, 3> twice{
      {{addr(2), 0}, {addr(2), dns::server_port}, {addr(3), 0}}};
  asked.set_servers(twice);
  CHECK(t.resolve(asked).code == dns::status::timed_out);
  CHECK_EQ(t.scripts[0].queries, 3u);
  CHECK_EQ(t.scripts[1].queries, 3u);
}

TEST_CASE("dns failures: a config outside its ranges is refused, and says which field") {
  failing_lab t;
  // What the constructor throws, or "".
  const auto refused = [&](auto&& change) -> std::string {
    dns::config cfg = t.cfg;
    change(cfg);
    try {
      dns::resolver asked(t.source, t.sim.ex, t.pool, cfg);
    } catch (const vtr::invalid_argument& e) {
      return e.is(dns::config_error::timeout)       ? "timeout"
             : e.is(dns::config_error::attempts)    ? "attempts"
             : e.is(dns::config_error::failure_ttl) ? "failure_ttl"
                                                    : "?";
    }
    return "";
  };
  CHECK_EQ(refused([](dns::config& c) { c.timeout = {}; }), std::string("timeout"));
  CHECK_EQ(refused([](dns::config& c) { c.timeout = {1}; }), std::string());
  CHECK_EQ(refused([](dns::config& c) { c.attempts = 0; }), std::string("attempts"));
  CHECK_EQ(refused([](dns::config& c) { c.attempts = 3; }), std::string());
  CHECK_EQ(refused([](dns::config& c) { c.attempts = 4; }), std::string("attempts"));
  CHECK_EQ(refused([](dns::config& c) { c.failure_ttl = 0; }), std::string("failure_ttl"));
  CHECK_EQ(refused([](dns::config& c) { c.failure_ttl = 31; }), std::string("failure_ttl"));
  CHECK_EQ(refused([](dns::config& c) { c.failure_ttl = c.max_failure_ttl = 300; }), std::string());
  CHECK_EQ(refused([](dns::config& c) { c.max_failure_ttl = 301; }), std::string("failure_ttl"));
}
