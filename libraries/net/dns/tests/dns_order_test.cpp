// A resolver that asks a silent server last (dns::silent_last, decision 0248 item 11): what a
// dead first server costs, what a single lost packet does not do, when the server gets another
// chance, and what a stand-in's "there is no such name" is worth. On the native stack over a
// simulated segment, with three scripted servers.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/full_card.hpp>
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
// As silent_last alone, but for the cases that call look_before_each.
using patient = dns::resolver<sockets, exec::executor, 8, alloc::default_pool, dns::no_streams,
                              dns::silent_last_renewed>;

// Host 1 asks hosts 2, 3 and 4. All know a.test to d.test; the first alone knows inside.test.
struct office {
  explicit office(std::size_t servers = 2) {
    for (std::size_t i = 0; i < scripts.size(); ++i) {
      net::stack& host = sim.add_host(static_cast<std::uint8_t>(i + 2)).net;
      for (std::size_t n = 0; n < 4; ++n)
        scripts[i].hosts[n] = {names[n], addr(80), 300};
      sim.ex.spawn(serve(host, scripts[i], stop.token()));
      endpoints[i] = {addr(static_cast<std::uint8_t>(i + 2)), dns::server_port};
    }
    for (server_script& each : scripts)
      each.negative_ttl = 3600; // a no may be remembered for longer than a server is asked last
    scripts[0].hosts[4] = {"inside.test", addr(81), 300};
    asked.set_servers(std::span(endpoints).first(servers));
  }
  ~office() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  static task<void> serve(net::stack& host, server_script& script, io::cancel_token stop) {
    fixed_buffer_pool<2048, 4> buffers;
    auto socket = host.udp_bind(dns::server_port);
    co_await dns::testing::serve(socket, buffers, script, stop);
  }
  static task<void> look(office& self, const char* host, time::duration limit,
                         std::optional<dns::result>* out) {
    *out = co_await self.asked.resolve(host, dns::family::ipv4, limit);
  }
  static task<void> look6(office& self, const char* host, std::optional<dns::result>* out) {
    *out = co_await self.asked.resolve(host, dns::family::ipv6);
  }
  dns::result resolve(const char* host, time::duration limit = seconds(100)) {
    std::optional<dns::result> out;
    const instant start = sim.ex.now();
    VTR_ASSERT(sim.run(look(*this, host, limit, &out), seconds(120)));
    took_ms = (sim.ex.now() - start).ns / 1'000'000;
    return *out;
  }
  // The same, as "found in 2000 ms" with the whole seconds alone: the segment takes a little.
  std::string say(const char* host, time::duration limit = seconds(100)) {
    const dns::result found = resolve(host, limit);
    return std::string(dns::describe(found.code)) + ", " + std::to_string(took_ms / 1000) + " s";
  }
  std::string queries() const {
    return std::to_string(scripts[0].queries) + " " + std::to_string(scripts[1].queries) + " " +
           std::to_string(scripts[2].queries);
  }
  void wait(duration span) { net::testing::detail::run_for(sim, span); }
  static task<void> back_after(office& self, duration span) {
    co_await io::pause_until(self.sim.ex, self.sim.ex.now() + span, self.stop.token());
    self.scripts[0].mode = reply::answer;
  }
  // The first server is silent, and known to be.
  void first_dies() {
    scripts[0].mode = reply::silent;
    CHECK_EQ(say("a.test"), "found, 2 s");
    CHECK_EQ(say("b.test"), "found, 2 s");
  }

  static constexpr std::array names{"a.test", "b.test", "c.test", "d.test"};
  net::testing::sim_network sim;
  net::stack& client = sim.add_host(1).net;
  std::array<server_script, 3> scripts{};
  std::array<io::ipv4_endpoint, 3> endpoints{};
  io::cancel_source stop;
  fixed_buffer_pool<2048, 8> pool;
  sockets source{net::udp_socket_source{&client}};
  patient asked{source, sim.ex, pool, dns::config{.seed = random::key{7, 7}}};
  std::int64_t took_ms = 0;
};

} // namespace

TEST_CASE("dns order: a dead first server costs two lookups its two seconds, and the next none") {
  office t;
  t.first_dies();
  CHECK_EQ(t.say("c.test"), "found, 0 s");
  CHECK_EQ(t.say("d.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "2 4 0");
}

TEST_CASE("dns order: a server that no query can be sent to costs no time, and its stand-in's \"no "
          "such name\" is remembered for a second alone") {
  office t;
  // Another network, to which this machine knows no way.
  t.endpoints[0] = {io::ipv4_address::from_octets(203, 0, 113, 1), dns::server_port};
  t.asked.set_servers(std::span(t.endpoints).first(2));
  for (const char* each : office::names)
    CHECK_EQ(t.say(each), "found, 0 s");
  CHECK_EQ(t.queries(), "0 4 0");
  CHECK_EQ(t.say("inside.test"), "there is no such name, 0 s");
  t.wait(seconds(1));
  CHECK_EQ(t.say("inside.test"), "there is no such name, 0 s");
  CHECK_EQ(t.queries(), "0 6 0");
}

TEST_CASE("dns order: when no query can be sent to any server, a lookup takes the time of one") {
  office t;
  t.endpoints[0] = {io::ipv4_address::from_octets(203, 0, 113, 1), dns::server_port};
  t.endpoints[1] = {io::ipv4_address::from_octets(203, 0, 113, 2), dns::server_port};
  t.asked.set_servers(std::span(t.endpoints).first(2));
  for (int i = 0; i < 2; ++i) { // and it is not remembered: the way may be back at any moment
    CHECK_EQ(t.resolve("a.test").code, dns::status::timed_out);
    CHECK_EQ(t.took_ms, 10000);
  }
}

TEST_CASE("dns order: servers that reply are asked as they were given") {
  office t;
  for (const char* name : office::names)
    CHECK_EQ(t.say(name), "found, 0 s");
  CHECK_EQ(t.queries(), "4 0 0");
}

TEST_CASE("dns order: a server that fails is not a silent one: its reply is there at once") {
  office t;
  t.scripts[0].mode = reply::server_failure;
  for (const char* name : office::names)
    CHECK_EQ(t.say(name), "found, 0 s");
  CHECK_EQ(t.queries(), "4 4 0");
  t.scripts[1].mode = reply::server_failure;
  CHECK_EQ(t.resolve("inside.test").code, dns::status::server_failure);
  CHECK(t.took_ms < 1000);
  CHECK_EQ(t.queries(), "5 5 0"); // and not again: they would say the same
}

TEST_CASE("dns order: two questions without a reply make a server silent only when they follow "
          "each other") {
  office t;
  t.scripts[0].mode = reply::silent;
  CHECK_EQ(t.say("a.test"), "found, 2 s");
  t.scripts[0].mode = reply::answer;
  CHECK_EQ(t.say("b.test"), "found, 0 s");
  t.scripts[0].mode = reply::silent;
  CHECK_EQ(t.say("c.test"), "found, 2 s");
  t.scripts[0].mode = reply::answer;
  CHECK_EQ(t.say("d.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "4 2 0");
}

TEST_CASE("dns order: after five minutes one lookup asks a silent server in its place again, and "
          "it stays last when it is still silent") {
  office t;
  t.first_dies();
  t.wait(seconds(4 * 60 + 59));
  CHECK_EQ(t.say("c.test"), "found, 0 s");
  t.wait(seconds(1));
  CHECK_EQ(t.say("d.test"), "found, 2 s"); // the trial
  t.wait(seconds(1));                      // past a.test's 300 s
  CHECK_EQ(t.say("a.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "3 5 0");
}

TEST_CASE("dns order: a silent server that replies at its trial has its place back") {
  office t;
  t.first_dies();
  t.scripts[0].mode = reply::answer;
  CHECK_EQ(t.say("c.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "2 3 0"); // not asked yet
  t.wait(seconds(301));
  CHECK_EQ(t.say("d.test"), "found, 0 s");
  CHECK_EQ(t.say("a.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "4 3 0");
}

TEST_CASE("dns order: only one lookup of several at once pays for a silent server's trial") {
  office t;
  t.first_dies();
  t.wait(seconds(301));
  std::array<std::optional<dns::result>, 3> found;
  t.sim.ex.spawn(office::look(t, "a.test", seconds(100), &found[0]));
  t.sim.ex.spawn(office::look(t, "b.test", seconds(100), &found[1]));
  t.sim.ex.spawn(office::look(t, "c.test", seconds(100), &found[2]));
  t.wait(seconds(1));
  CHECK_EQ((found[0] ? 1 : 0) + (found[1] ? 1 : 0) + (found[2] ? 1 : 0), 2);
  t.wait(seconds(2));
  CHECK(found[0] && found[1] && found[2]);
}

TEST_CASE("dns order: a silent server is still asked when the others cannot say, and then has its "
          "place back") {
  office t;
  t.first_dies();
  t.scripts[0].mode = reply::answer;
  t.scripts[1].mode = reply::server_failure;
  CHECK_EQ(t.say("c.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "3 3 0");
  CHECK_EQ(t.say("d.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "4 3 0");
}

TEST_CASE("dns order: when every server is silent they are asked as they were given") {
  office t;
  t.scripts[0].mode = t.scripts[1].mode = reply::silent;
  CHECK_EQ(t.say("a.test"), std::string(dns::describe(dns::status::timed_out)) + ", 20 s");
  CHECK_EQ(t.queries(), "3 3 0");
  t.scripts[0].mode = t.scripts[1].mode = reply::answer;
  CHECK_EQ(t.say("b.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "4 3 0");
}

TEST_CASE("dns order: of three servers with the first two dead, the third is asked first") {
  office t(3);
  t.scripts[0].mode = t.scripts[1].mode = reply::silent;
  CHECK_EQ(t.say("a.test"), "found, 4 s");
  CHECK_EQ(t.say("b.test"), "found, 4 s");
  CHECK_EQ(t.say("c.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "2 2 3");
}

TEST_CASE("dns order: a name that only the first server knows is found when one packet is lost") {
  office t;
  t.scripts[0].mode = reply::silent;
  t.sim.ex.spawn(office::back_after(t, milliseconds(1900))); // before it is asked once more
  CHECK_EQ(t.say("inside.test"), "found, 2 s");
  CHECK_EQ(t.queries(), "2 1 0");
}

TEST_CASE("dns order: \"no such name\" from a stand-in is remembered for a second alone, and a "
          "name that only the first server knows is found once that is back") {
  office t;
  t.scripts[0].mode = reply::silent;
  // The first question, the second server's no, and the first asked once more.
  CHECK_EQ(t.say("inside.test"), "there is no such name, 4 s");
  CHECK_EQ(t.queries(), "2 1 0");
  CHECK(t.resolve("inside.test").from_cache);
  t.wait(seconds(1));
  const dns::result again = t.resolve("inside.test");
  CHECK(again.code == dns::status::no_such_name);
  CHECK(!again.from_cache);
  CHECK_EQ(t.took_ms / 1000, 0);
  CHECK_EQ(t.queries(), "2 2 0");
  t.scripts[0].mode = reply::answer;
  t.wait(seconds(301));
  CHECK_EQ(t.say("inside.test"), "found, 0 s");
}

TEST_CASE("dns order: \"no such name\" from the first server is remembered, though a later one is "
          "silent") {
  office t;
  t.scripts[1].mode = reply::silent;
  t.scripts[0].mode = reply::server_failure;
  CHECK(t.resolve("a.test").code == dns::status::server_failure); // the second misses twice
  t.scripts[0].mode = reply::answer;
  CHECK(!t.resolve("nowhere.test").from_cache);
  t.wait(seconds(3000)); // for as long as it said
  const dns::result again = t.resolve("nowhere.test");
  CHECK(again.code == dns::status::no_such_name);
  CHECK(again.from_cache);
}

TEST_CASE("dns order: flush forgets who was silent, and so does a time without servers") {
  for (const bool flush : {true, false}) {
    office t;
    t.first_dies();
    t.scripts[0].mode = reply::answer;
    if (flush) {
      t.asked.flush();
    } else {
      t.asked.set_servers({});
      t.asked.set_servers(std::span(t.endpoints).first(2));
    }
    CHECK_EQ(t.say("c.test"), "found, 0 s");
    CHECK_EQ(t.queries(), "3 2 0");
  }
}

TEST_CASE("dns order: a silent server that stays when the servers change is still known, at its "
          "new place too") {
  office t;
  t.first_dies();
  const std::array now{t.endpoints[2], t.endpoints[0], t.endpoints[1]};
  t.asked.set_servers(now);
  t.scripts[2].mode = reply::server_failure;
  CHECK_EQ(t.say("c.test"), "found, 0 s"); // from the second: the first is asked last
  CHECK_EQ(t.queries(), "2 3 1");
}

TEST_CASE("dns order: a server that takes the place of a silent one is not taken for silent") {
  office t;
  t.first_dies();
  const std::array now{t.endpoints[2], t.endpoints[1]};
  t.asked.set_servers(now);
  CHECK_EQ(t.say("c.test"), "found, 0 s");
  CHECK_EQ(t.queries(), "2 2 1");
}

TEST_CASE("dns order: a lookup that is given up after half a server's time tells of a silent "
          "server, and one given up sooner does not") {
  for (const bool long_enough : {true, false}) {
    office t;
    t.scripts[0].mode = reply::silent;
    const duration limit = milliseconds(long_enough ? 1000 : 999);
    CHECK(t.resolve("a.test", limit).code == dns::status::timed_out);
    CHECK(t.resolve("b.test", limit).code == dns::status::timed_out);
    CHECK(t.resolve("c.test", limit).code ==
          (long_enough ? dns::status::ok : dns::status::timed_out));
  }
}

TEST_CASE("dns order: a server is not silent for the time in which the network card was full") {
  office t;
  CHECK_EQ(t.say("d.test"), "found, 0 s"); // where the server is, is known
  t.scripts[0].mode = reply::silent;
  net::testing::full_card card(t.client);
  for (const char* name : {"a.test", "b.test"}) {
    card.places = 0;
    t.sim.w.at(t.sim.ex.now() + milliseconds(900), [&] { card.places = 100; });
    const auto asked = t.scripts[0].queries;
    CHECK(t.resolve(name, milliseconds(1000)).code == dns::status::timed_out);
    CHECK_EQ(t.scripts[0].queries, asked + 1); // it did get the question, 100 ms before the end
  }
  CHECK(t.resolve("c.test", milliseconds(1000)).code == dns::status::timed_out);
}

TEST_CASE("dns order: a lookup whose questions left just before its end leaves no failure behind") {
  office t(1);
  CHECK_EQ(t.say("d.test"), "found, 0 s"); // where the server is, is known
  t.scripts[0].mode = reply::silent;       // for it has no time to answer
  net::testing::full_card card(t.client);
  for (const int ends : {2000, 6000, 10000}) // a lookup's three askings
    t.sim.w.at(t.sim.ex.now() + milliseconds(ends - 100), [&] { card.places = 1; });
  CHECK(t.resolve("a.test").code == dns::status::timed_out);
  CHECK_EQ(card.taken, 3u);
  card.places = 100;
  t.scripts[0].mode = reply::answer;
  CHECK_EQ(t.say("a.test"), "found, 0 s");
}

TEST_CASE("dns order: a lookup under way when the servers change asks none that is not there, and "
          "says nothing of the new ones") {
  office t;
  t.scripts[0].mode = reply::silent;
  std::optional<dns::result> found;
  t.sim.ex.spawn(office::look(t, "a.test", seconds(100), &found));
  t.wait(seconds(1));
  t.asked.set_servers(std::span(t.endpoints).subspan(2, 1));
  t.wait(seconds(10));
  REQUIRE(found);
  CHECK_EQ(t.scripts[1].queries, 0u);
  t.scripts[2].hosts[5] = {"new.test", addr(82), 300};
  CHECK_EQ(t.say("new.test"), "found, 0 s");
}

TEST_CASE("dns order: of three servers the last is taken away while a lookup is about to ask it, "
          "and it is not asked") {
  office t(3);
  t.first_dies(); // from now on they are asked in the order 2, 3, 1
  t.scripts[1].mode = reply::silent;
  std::optional<dns::result> found;
  t.sim.ex.spawn(office::look(t, "c.test", seconds(100), &found));
  t.wait(seconds(1));
  t.asked.set_servers(std::span(t.endpoints).first(2));
  t.wait(seconds(20));
  REQUIRE(found);
  CHECK_EQ(t.scripts[2].queries, 0u);
}

namespace {
// What a program hears of its name servers while a lookup runs: `after` that time there are the
// `count` from the one at `from` on, or from another one on at each look.
struct news {
  office& place;
  duration after{};
  unsigned asked_second = 0; // and once the second server was asked so often
  std::size_t from = 0;
  std::size_t count = 0;
  bool restless = false;
  std::size_t looks = 0;
  bool told = false;
  static void look(void* who) noexcept {
    news& self = *static_cast<news*>(who);
    const std::span<const io::ipv4_endpoint> all = self.place.endpoints;
    if (self.restless)
      self.place.asked.set_servers(all.subspan(self.looks++ % 2, self.count));
    else if (self.place.sim.ex.now() - instant{} >= self.after &&
             self.place.scripts[1].queries >= self.asked_second && !std::exchange(self.told, true))
      self.place.asked.set_servers(all.subspan(self.from, self.count));
  }
};
} // namespace

TEST_CASE("dns order: a server that comes while the first is silent is asked next") {
  office t(1);
  news of{.place = t, .after = seconds(1), .count = 2};
  t.asked.look_before_each(news::look, &of);
  t.scripts[0].mode = reply::silent;
  CHECK_EQ(t.say("a.test"), "found, 2 s");
  CHECK_EQ(t.queries(), "1 1 0");
}

TEST_CASE("dns order: \"no such name\" from a server that comes while the first is silent is not "
          "remembered, and the first is asked once more") {
  // The first loses one packet and answers from then on, or stays silent.
  for (const bool back : {true, false}) {
    office t(1);
    news of{.place = t, .after = seconds(1), .count = 2};
    t.asked.look_before_each(news::look, &of);
    t.scripts[0].mode = reply::silent;
    if (back)
      t.sim.ex.spawn(office::back_after(t, milliseconds(1900)));
    CHECK_EQ(t.say("inside.test"), back ? "found, 2 s" : "there is no such name, 4 s");
    CHECK_EQ(t.queries(), "2 1 0");
    t.scripts[0].mode = reply::answer;
    t.wait(seconds(301));
    CHECK_EQ(t.say("inside.test"), "found, 0 s");
  }
}

TEST_CASE("dns order: a lookup remembers who was silent in it, also when flush forgets it "
          "meanwhile") {
  for (const bool third_comes : {false, true}) {
    office t;
    t.scripts[0].mode = reply::silent;
    std::optional<dns::result> found;
    t.sim.ex.spawn(office::look(t, "inside.test", seconds(100), &found));
    // The second has the question, and its answer is on the way.
    REQUIRE(t.sim.run_until([&] { return t.scripts[1].queries == 1; }, seconds(5)));
    REQUIRE(!found);
    t.asked.flush();
    if (third_comes)
      t.asked.set_servers(t.endpoints);
    t.scripts[0].mode = reply::answer;
    t.wait(seconds(1));
    REQUIRE(found);
    CHECK(found->code == dns::status::ok);
    CHECK_EQ(t.queries(), "2 1 0"); // the third stands behind the one that said no
  }
}

TEST_CASE("dns order: \"no such name\" from a stand-in counts no more once the servers are others "
          "and the new one knows the name") {
  office t;
  t.scripts[2].hosts[5] = {"third.test", addr(82), 300};
  news of{.place = t, .asked_second = 1, .from = 2, .count = 1};
  t.asked.look_before_each(news::look, &of);
  t.scripts[0].mode = reply::silent;
  CHECK_EQ(t.say("third.test"), "found, 2 s");
  CHECK_EQ(t.queries(), "1 1 1");
}

TEST_CASE("dns order: \"no such name\" from a stand-in that is gone is not given when the new "
          "server says nothing") {
  office t;
  news of{.place = t, .asked_second = 1, .from = 2, .count = 1};
  t.asked.look_before_each(news::look, &of);
  t.scripts[0].mode = t.scripts[2].mode = reply::silent;
  CHECK(t.resolve("third.test").code == dns::status::timed_out);
  CHECK_EQ(t.queries(), "1 1 3");
}

TEST_CASE("dns order: \"no such name\" from a stand-in is its own once the silent one is gone") {
  office t;
  news of{.place = t, .asked_second = 1, .from = 1, .count = 2};
  t.asked.look_before_each(news::look, &of);
  t.scripts[0].mode = reply::silent;
  // Those that it has now are the second, which is the first of them, and the third.
  CHECK_EQ(t.say("third.test"), "there is no such name, 2 s");
  CHECK_EQ(t.queries(), "1 1 0");
}

TEST_CASE("dns order: a server that comes and cannot say does not end the lookup while the first "
          "may only have lost a packet") {
  office t(1);
  t.scripts[1].mode = reply::server_failure;
  news of{.place = t, .after = seconds(1), .count = 2};
  t.asked.look_before_each(news::look, &of);
  t.scripts[0].mode = reply::silent;
  t.sim.ex.spawn(office::back_after(t, milliseconds(1900)));
  CHECK_EQ(t.say("inside.test"), "found, 2 s");
  CHECK_EQ(t.queries(), "2 1 0");
}

TEST_CASE("dns order: \"no such name\" from the second is remembered for a second alone when the "
          "first could not say, as a router does that was just switched on") {
  office t;
  t.scripts[0].mode = reply::server_failure;
  CHECK_EQ(t.say("inside.test"), "there is no such name, 0 s");
  t.scripts[0].mode = reply::answer;
  t.wait(seconds(1));
  CHECK_EQ(t.say("inside.test"), "found, 0 s");
}

TEST_CASE("dns order: one that comes late has three questions of its own, and the first no more") {
  office t(1);
  news of{.place = t, .after = seconds(3), .count = 2};
  t.asked.look_before_each(news::look, &of);
  t.scripts[0].mode = t.scripts[1].mode = reply::silent;
  // 2 and 4 s for the first alone, the same for the second, and 4 s for each at the end.
  CHECK(t.resolve("a.test").code == dns::status::timed_out);
  CHECK_EQ(t.took_ms / 1000, 20);
  CHECK_EQ(t.queries(), "3 3 0");
}

TEST_CASE("dns order: servers that are others at each look end a lookup after nine questions") {
  office t(1);
  news of{.place = t, .count = 1, .restless = true};
  t.asked.look_before_each(news::look, &of);
  t.scripts[0].mode = t.scripts[1].mode = reply::silent;
  CHECK(t.resolve("a.test").code == dns::status::timed_out);
  CHECK_EQ(t.took_ms / 1000, 18);
  CHECK_EQ(t.queries(), "5 4 0");
}

TEST_CASE(
    "dns order: a lookup whose servers go before its first question says that there are none, "
    "and one that has begun goes on with those that it has") {
  for (const bool begun : {false, true}) {
    office t;
    news of{.place = t, .after = seconds(begun ? 1 : 0), .count = 0};
    t.asked.look_before_each(news::look, &of);
    t.scripts[0].mode = reply::silent;
    CHECK(t.resolve("a.test").code == (begun ? dns::status::ok : dns::status::no_servers));
    CHECK_EQ(t.took_ms / 1000, begun ? 2 : 0);
    CHECK_EQ(t.queries(), begun ? "1 1 0" : "0 0 0");
    CHECK(t.resolve("a.test").code == dns::status::no_servers); // nor from its memory
  }
  office t; // and the same for a "no"
  news of{.place = t, .after = seconds(1), .count = 0};
  t.asked.look_before_each(news::look, &of);
  t.scripts[0].mode = reply::silent;
  CHECK(t.resolve("nowhere.test").code == dns::status::no_such_name);
  CHECK(t.resolve("nowhere.test").code == dns::status::no_servers);
}

TEST_CASE(
    "dns order: that a name has no address of the kind is still that when the servers changed "
    "before the lookup's end") {
  office t;
  news of{.place = t, .asked_second = 1, .count = 3};
  t.asked.look_before_each(news::look, &of);
  t.scripts[0].mode = reply::silent;
  std::optional<dns::result> out;
  t.sim.ex.spawn(office::look6(t, "a.test", &out));
  REQUIRE(t.sim.run_until([&] { return out.has_value(); }, seconds(60)));
  CHECK(of.told);
  CHECK(out->code == dns::status::no_data);
  CHECK_EQ(t.queries(), "2 1 0");
}

namespace {
// A lookup_watch that writes each wait as "S+T" (the server's last octet, the seconds from
// the wait's telling to its deadline) and each end as ".".
struct said_waits {
  const exec::executor* ex = nullptr;
  std::string said;
  void waiting(const dns::lookup_wait<io::ipv4_endpoint>& started) noexcept {
    said += std::to_string(started.server.address().value & 0xff) + "+" +
            std::to_string((started.until - ex->now()).ns / 1'000'000'000) + " ";
  }
  void waited() noexcept { said += ". "; }
};
task<void> watched_look(office& self, const char* host, said_waits* watch,
                        std::optional<dns::result>* out) {
  *out = co_await self.asked.resolve(host, dns::type_a, {}, *watch);
}
} // namespace

TEST_CASE("dns order: a watched lookup is told the wait for each server it asks, in its order, "
          "and each wait's end") {
  office t;
  t.first_dies(); // from now on the second server first
  t.scripts[1].mode = reply::silent;
  said_waits watch;
  watch.ex = &t.sim.ex;
  std::optional<dns::result> found;
  REQUIRE(t.sim.run(watched_look(t, "c.test", &watch, &found), seconds(120)));
  REQUIRE(found);
  CHECK(found->code == dns::status::timed_out);
  // Each round the second, then the first: 2 s each the first round, then 4 s each for the
  // two after; the last round asks the first, then the second.
  CHECK_EQ(watch.said, "3+2 . 2+2 . 3+4 . 2+4 . 2+4 . 3+4 . ");
}

TEST_CASE("dns order: with no buffer free a lookup ends at once, in this order too") {
  office t;
  std::array<lease, 8> taken;
  for (lease& each : taken)
    each = t.pool.try_acquire();
  CHECK(t.resolve("a.test").code == dns::status::no_resources);
  CHECK_EQ(t.took_ms, 0);
}
